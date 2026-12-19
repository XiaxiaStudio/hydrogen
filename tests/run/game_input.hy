// Deterministic golden test for gfx input scripts and input state.
import "../../stdlib/gfx/gfx.hy"

fn state_bits(st: InputState) -> Int {
    var b = 0
    if gfx_key_down(st, GFX_KEY_RIGHT) {
        b += 1
    }
    if gfx_key_pressed(st, GFX_KEY_RIGHT) {
        b += 2
    }
    if gfx_key_down(st, 65) {
        b += 4
    }
    if gfx_key_pressed(st, GFX_KEY_UP) {
        b += 8
    }
    if gfx_key_down(st, GFX_KEY_UP) {
        b += 16
    }
    b
}

fn main() {
    // Key name mapping.
    let names = ["up", "down", "left", "right", "enter", "esc", "space", "tab", "backspace",
        "shift", "ctrl", "alt", "home", "end", "pgup", "pgdn", "a", "R", "+", "450"]
    for n in names {
        println("key {} -> {}", n, gfx_input_key_name(n))
    }

    let text = "# demo script\n" + "frames 40\n" + "frame 10 keydown right\n" +
        "frame 5 keydown right\n" + "frame 5 keydown 65\n" + "frame 8 mousemove 10 20\n" +
        "frame 8 mousedown 1\n" + "frame 10 wheel -1\n" + "frame 12 keyup right\n" +
        "frame 12 mousedown 1\n" + "frame 15 keyup 65\n" + "frame 15 keydown up\n" +
        "frame 18 keydown up\n" + "frame 18 mousedown 1\n" + "frame 20 quit\n" +
        "frame 20 mouseup 1\n"
    match gfx_input_script_parse(text) {
        Result::Ok(sc) => {
            println("horizon={} groups={}", sc.horizon, sc.frames.len())
            var st = gfx_input_state_new()
            for f in 0..23 {
                st = gfx_input_apply_script(st, sc, f)
                let interesting = state_bits(st) != 0 || gfx_mouse_down(st, 1) ||
                    gfx_mouse_pressed(st, 1) || gfx_mouse_released(st, 1) || st.wheel != 0 ||
                    st.quit || f == 8 || f == 12 || f == 18 || f == 20
                if interesting {
                    println("f={} bits={} mouse=({},{}) btn1={} mp={} mr={} wheel={} quit={} chars={} rel={}",
                        f, state_bits(st), st.mouse_x, st.mouse_y, gfx_mouse_down(st, 1),
                        gfx_mouse_pressed(st, 1), gfx_mouse_released(st, 1), st.wheel, st.quit,
                        st.chars.len(), st.released.len())
                }
            }
            // Event at frame 10 (the unsorted 'keydown right' line) must not
            // create a second press edge after the frame 5 press.
            var st2 = gfx_input_state_new()
            var f2 = 0
            while f2 <= 10 {
                st2 = gfx_input_apply_script(st2, sc, f2)
                if f2 >= 5 {
                    println("right@{} down={} pressed={}", f2, gfx_key_down(st2, GFX_KEY_RIGHT),
                        gfx_key_pressed(st2, GFX_KEY_RIGHT))
                }
                f2 += 1
            }
        }
        Result::Err(e) => println("parse err: {}", e),
    }

    // Wheel accumulation within one frame and multiple events in one frame.
    let multi = "frame 0 mousemove 5 6\nframe 0 mousedown 2\nframe 0 wheel 1\nframe 0 wheel 2\n" +
        "frame 0 keydown enter\nframe 0 keydown 999\n"
    match gfx_input_script_parse(multi) {
        Result::Ok(sc2) => {
            let st3 = gfx_input_apply_script(gfx_input_state_new(), sc2, 0)
            println("multi: mouse=({},{}) btn2={} wheel={} enter={} k999={} chars={} quit={}",
                st3.mouse_x, st3.mouse_y, gfx_mouse_down(st3, 2), st3.wheel,
                gfx_key_down(st3, GFX_KEY_ENTER), gfx_key_down(st3, 999), st3.chars.len(), st3.quit)
        }
        Result::Err(e) => println("multi err: {}", e),
    }

    // Script parse errors.
    let bad_scripts = ["frame 0 jump", "frame x keydown a", "frame 0 keydown nope",
        "frame 1 mousedown 9", "frame 1 mousedown", "frame 1 mousemove 3", "frame 1 wheel x",
        "frame -1 keydown a", "frames -2", "frames abc", "frames 1 2", "frame 0 quit now",
        "hello world", "frame 2000000 keydown a"]
    for s in bad_scripts {
        match gfx_input_script_parse(s) {
            Result::Ok(_) => println("bad accepted: {}", s),
            Result::Err(e) => println("bad [{}]: {}", s, e),
        }
    }
    // Empty and comment-only scripts are valid with horizon 0.
    match gfx_input_script_parse("\n# only a comment\n  \n") {
        Result::Ok(sc) => println("empty: horizon={} groups={}", sc.horizon, sc.frames.len()),
        Result::Err(e) => println("empty err: {}", e),
    }
    // begin_frame clears edge state but keeps held keys and mouse position.
    let st4 = gfx_input_apply(gfx_input_state_new(), [InputEvent::KeyDown(65),
        InputEvent::MouseMove(7, 9), InputEvent::Wheel(3), InputEvent::MouseDown(3)])
    let st5 = gfx_input_begin_frame(st4)
    let st6 = gfx_input_apply(st4, [InputEvent::KeyUp(65), InputEvent::Quit])
    println("edges: before char={} wheel={} after char={} wheel={} held={} char2={} quit={}",
        st4.chars.len(), st4.wheel, st5.chars.len(), st5.wheel, gfx_key_down(st4, 65),
        st6.chars.len(), st6.quit)
}
