// Self-test for the optional X11 backend helpers (stdlib/gfx/x11.hy).
// Build/run with:
//   ./build/hydrogen run tests/games/x11_selftest.hy \
//       --include stdlib/gfx/x11_min.h --link X11
// Needs no X server: pointer helpers, key mapping and synthetic XEvent decoding
// are exercised without a display; x11_open() is expected to return a clear
// error when DISPLAY is unset (or opens/presents/closes a window when it is).
import "../../stdlib/gfx/gfx.hy"
import "../../stdlib/gfx/x11.hy"

fn zero_event(ev: Int) -> Unit {
    let r = memset(ev, 0, 256)
}

fn set_i32(ev: Int, off: Int, v: Int) -> Unit {
    let b = gfx_bytes_to_string( [v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF, (v >> 24) & 0xFF])
    let r = memcpy(ev + off, b, 4)
}

fn set_u64(ev: Int, off: Int, v: Int) -> Unit {
    x11_write_u64(ev, off, v)
}

fn show_events(label: String, evs: Array<InputEvent>) -> Unit {
    var st = gfx_input_state_new()
    st = gfx_input_apply(st, evs)
    println("{}: n={} mouse=({},{}) left={} right={} wheel={} quit={}", label, evs.len(),
        st.mouse_x, st.mouse_y, gfx_mouse_down(st, 1), gfx_mouse_down(st, 3), st.wheel, st.quit)
}

fn main() -> Int {
    // --- raw pointer helpers -------------------------------------------------
    let p = x11_ptr_alloc(32)
    x11_write_u64(p, 0, 0x1122334455667788)
    x11_write_u64(p, 8, 0x0A0B0C0D0E0F1011)
    println("ptr: u32@0={} i32@4={} u64@0={} u64@8={} byte@0={} byte@1={}", x11_ptr_read_u32(p, 0),
        x11_ptr_read_i32(p, 4), x11_ptr_read_u64(p, 0), x11_ptr_read_u64(p, 8),
        x11_ptr_read_byte(p, 0), x11_ptr_read_byte(p, 1))
    let neg = x11_ptr_alloc(8)
    set_i32(neg, 0,-5)
    println("ptr: neg_i32={} neg_bytes={} {} {} {}", x11_ptr_read_i32(neg, 0), x11_ptr_read_byte(neg, 0),
        x11_ptr_read_byte(neg, 1), x11_ptr_read_byte(neg, 2), x11_ptr_read_byte(neg, 3))
    let sc = x11_ptr_alloc(8)
    let mem = memmove(sc, p, 2)
    println("ptr: memmove_len={} b0={} b1={}", mem.len(), gfx_byte_value(mem[0]),
        gfx_byte_value(mem[1]))
    x11_ptr_free(sc)
    x11_ptr_free(neg)
    x11_ptr_free(p)

    // --- key mapping ---------------------------------------------------------
    let keysyms = [0xFF1B, 0xFF0D, 0xFF09, 0xFF08, 0xFF51, 0xFF52, 0xFF53, 0xFF54, 0xFFE1, 0xFFE3,
        0xFFE9, 0xFF50, 0xFF57, 0xFF55, 0xFF56, 32, 97, 122, 65, 43, 10, 48, 0x1000000]
    for ks in keysyms {
        println("key 0x{} -> {}", gfx_hex64(ks), x11_key_from_keysym(ks))
    }

    // --- synthetic XEvent decoding (64-bit Xlib layout) ----------------------
    let ev = x11_ptr_alloc(256)
    let scratch = x11_ptr_alloc(16)
    zero_event(ev)
    set_i32(ev, 0, X11_EVENT_MOTION_NOTIFY)
    set_i32(ev, 64, 123)
    set_i32(ev, 68, 45)
    show_events("motion", x11_decode_event_basic(ev, scratch, 777, X11_EVENT_MOTION_NOTIFY))
    zero_event(ev)
    set_i32(ev, 0, X11_EVENT_BUTTON_PRESS)
    set_i32(ev, 64, 10)
    set_i32(ev, 68, 20)
    set_i32(ev, 84, 1)
    show_events("press1", x11_decode_event_basic(ev, scratch, 777, X11_EVENT_BUTTON_PRESS))
    zero_event(ev)
    set_i32(ev, 0, X11_EVENT_BUTTON_RELEASE)
    set_i32(ev, 64, 10)
    set_i32(ev, 68, 20)
    set_i32(ev, 84, 1)
    show_events("release1", x11_decode_event_basic(ev, scratch, 777, X11_EVENT_BUTTON_RELEASE))
    zero_event(ev)
    set_i32(ev, 0, X11_EVENT_BUTTON_PRESS)
    set_i32(ev, 84, 4)
    show_events("wheel_up", x11_decode_event_basic(ev, scratch, 777, X11_EVENT_BUTTON_PRESS))
    zero_event(ev)
    set_i32(ev, 0, X11_EVENT_BUTTON_PRESS)
    set_i32(ev, 84, 5)
    show_events("wheel_down", x11_decode_event_basic(ev, scratch, 777, X11_EVENT_BUTTON_PRESS))
    zero_event(ev)
    set_i32(ev, 0, X11_EVENT_CLIENT_MESSAGE)
    set_u64(ev, 40, 777)
    set_u64(ev, 56, 777)
    show_events("wm_delete", x11_decode_event_basic(ev, scratch, 777, X11_EVENT_CLIENT_MESSAGE))
    zero_event(ev)
    set_i32(ev, 0, X11_EVENT_CLIENT_MESSAGE)
    set_u64(ev, 40, 777)
    set_u64(ev, 56, 888)
    show_events("wm_other", x11_decode_event_basic(ev, scratch, 777, X11_EVENT_CLIENT_MESSAGE))
    zero_event(ev)
    set_i32(ev, 0, X11_EVENT_DESTROY_NOTIFY)
    show_events("destroy", x11_decode_event_basic(ev, scratch, 777, X11_EVENT_DESTROY_NOTIFY))
    zero_event(ev)
    show_events("expose", x11_decode_event_basic(ev, scratch, 777, 12))
    x11_ptr_free(scratch)
    x11_ptr_free(ev)

    // --- open/present/close (no display expected in headless CI) -------------
    match x11_open("hydrogen x11 selftest", 64, 48) {
        Result::Ok(win) => {
            let evs = x11_poll_events(win)
            var cmds: Array<GfxCmd> = []
            cmds.push(gfx_fill_rect(2, 2, 20, 10, GFX_RED))
            cmds.push(gfx_draw_line(0, 0, 63, 47, GFX_GREEN))
            cmds.push(gfx_draw_rect(0, 0, 64, 48, GFX_WHITE))
            cmds.push(gfx_text(4, 20, "Hi", GFX_YELLOW, 1))
            cmds.push(gfx_set_clip(0, 0, 32, 48))
            cmds.push(gfx_fill_rect(30, 30, 20, 10, GFX_BLUE))
            cmds.push(gfx_reset_clip())
            var imgs: Array<Image> = []
            imgs.push(gfx_image_new(4, 4, 0xFF00FF00))
            cmds.push(gfx_blit(0, 0, 0, 4, 4, 10, 30))
            x11_present(win, GFX_BLACK, cmds, imgs)
            x11_set_title(win, "hydrogen x11 selftest (presented)")
            x11_close(win)
            println("open: ok presented events={}", evs.len())
        }
        Result::Err(e) => println("open: {}", e),
    }
    0
}
