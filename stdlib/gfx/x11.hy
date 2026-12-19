// Optional X11 window backend for the Hydrogen gfx library, built on extern "C"
// FFI to libX11 (no X11 headers needed; see x11_min.h).
//
// Build/run an X11-enabled program with:
//   ./build/hydrogen run <prog.hy> --include stdlib/gfx/x11_min.h --link X11 -- <args>
//   ./build/hydrogen build <prog.hy> -o prog --include stdlib/gfx/x11_min.h --link X11
// Without a running X server x11_open() returns Result::Err("x11: cannot open
// display ...") and examples fall back to headless mode or report the error.
//
// Presentation replays the same GfxCmd list used for headless rendering with
// X11 primitives (XFillRectangle / XDrawLine / XDrawPoint), so the geometry
// matches the software rasterizer.  Pixels are 0xRRGGBB on the default TrueColor
// visual; alpha is ignored (X11 has no alpha blending for these primitives).
//
// LIMITATIONS (see docs/GAME_DEV.md):
//   * Hydrogen's C FFI supports at most 8 integer/pointer arguments per call, so
//     XCreateImage/XPutImage (10 args each) cannot be called yet.  Image blits
//     are therefore drawn as per-pixel rectangles (fine for small sprites), and
//     XCreateSimpleWindow is called with its first 8 arguments (the initial
//     background pixel is unspecified until the first present()).
//   * Event decoding reads the XEvent struct from a malloc'd buffer through a
//     small libc pointer helper (memmove returns the destination as an H string);
//     this assumes the Linux 64-bit Xlib XEvent layout.
//   * No window resize handling, no auto-repeat detection, no alpha blending.
//
// The pointer helpers at the top (x11_ptr_*) are unsafe and exist only for this
// backend and its tests: they read/write raw C memory on little-endian Linux.
import "gfx.hy"

// --- Xlib (prototypes in x11_min.h) ----------------------------------------
extern "C" fn XOpenDisplay(name: Int) -> Int;
extern "C" fn XCloseDisplay(display: Int) -> Int;
extern "C" fn XDefaultScreen(display: Int) -> Int;
extern "C" fn XDefaultVisual(display: Int, screen: Int) -> Int;
extern "C" fn XDefaultDepth(display: Int, screen: Int) -> Int;
extern "C" fn XRootWindow(display: Int, screen: Int) -> Int;
extern "C" fn XCreateSimpleWindow(
    display: Int, parent: Int, x: Int, y: Int, w: Int, h: Int, border_width: Int, border: Int,
) -> Int;
extern "C" fn XStoreName(display: Int, window: Int, name: String) -> Int;
extern "C" fn XSelectInput(display: Int, window: Int, mask: Int) -> Int;
extern "C" fn XMapWindow(display: Int, window: Int) -> Int;
extern "C" fn XCreateGC(display: Int, drawable: Int, mask: Int, values: Int) -> Int;
extern "C" fn XFreeGC(display: Int, gc: Int) -> Int;
extern "C" fn XSetForeground(display: Int, gc: Int, pixel: Int) -> Int;
extern "C" fn XFillRectangle(
    display: Int, drawable: Int, gc: Int, x: Int, y: Int, w: Int, h: Int,
) -> Int;
extern "C" fn XDrawLine(
    display: Int, drawable: Int, gc: Int, x1: Int, y1: Int, x2: Int, y2: Int,
) -> Int;
extern "C" fn XDrawPoint(display: Int, drawable: Int, gc: Int, x: Int, y: Int) -> Int;
extern "C" fn XSync(display: Int, discard: Int) -> Int;
extern "C" fn XFlush(display: Int) -> Int;
extern "C" fn XPending(display: Int) -> Int;
extern "C" fn XNextEvent(display: Int, event: Int) -> Int;
extern "C" fn XLookupString(event: Int, buffer: Int, nbytes: Int, keysym: Int, status: Int) -> Int;
extern "C" fn XInternAtom(display: Int, name: String, only_if_exists: Int) -> Int;
extern "C" fn XSetWMProtocols(display: Int, window: Int, protocols: Int, count: Int) -> Int;
extern "C" fn XDestroyWindow(display: Int, window: Int) -> Int;

// --- libc (not in x11_min.h; default raw-64 ABI) ---------------------------
extern "C" fn malloc(n: Int) -> Int;
extern "C" fn free(p: Int) -> Unit;
extern "C" fn memset(dst: Int, c: Int, n: Int) -> Int;
extern "C" fn memcpy(dst: Int, src: String, n: Int) -> Int;
// memmove returns its destination pointer, declared as String so the FFI copies
// the bytes at `dst` (a small NUL-terminated scratch window) into an H string.
extern "C" fn memmove(dst: Int, src: Int, n: Int) -> String;

// X11 event type numbers (X11/X.h).
const X11_EVENT_KEY_PRESS: Int = 2
const X11_EVENT_KEY_RELEASE: Int = 3
const X11_EVENT_BUTTON_PRESS: Int = 4
const X11_EVENT_BUTTON_RELEASE: Int = 5
const X11_EVENT_MOTION_NOTIFY: Int = 6
const X11_EVENT_DESTROY_NOTIFY: Int = 17
const X11_EVENT_CLIENT_MESSAGE: Int = 33

// Event mask: KeyPress|KeyRelease|ButtonPress|ButtonRelease|PointerMotion|Exposure|StructureNotify.
const X11_EVENT_MASK: Int = 1 + 2 + 4 + 8 + 64 + 32768 + 131072

// Offsets inside XEvent / XButtonEvent / XMotionEvent / XClientMessageEvent
// for the 64-bit Linux Xlib ABI.
const X11_OFF_TYPE: Int = 0
const X11_OFF_X: Int = 64
const X11_OFF_Y: Int = 68
const X11_OFF_BUTTON: Int = 84
const X11_OFF_MESSAGE_TYPE: Int = 40
const X11_OFF_DATA_L0: Int = 56

const X11_EVENT_BUF_SIZE: Int = 256

// --- Raw pointer helpers (little-endian Linux only; used by the backend) ----

fn x11_ptr_alloc(n: Int) -> Int {
    let p = malloc(n)
    if p == 0 {
        panic("x11: out of memory")
    }
    let r = memset(p, 0, n)
    p
}

fn x11_ptr_free(p: Int) -> Unit {
    if p != 0 {
        free(p)
    }
}

// Read one byte at p + off using scratch (a malloc'd buffer of >= 8 bytes).
fn x11_read_byte_scratch(scratch: Int, p: Int, off: Int) -> Int {
    let s = memmove(scratch, p + off, 1)
    if s.len() == 0 {
        return 0
    }
    gfx_byte_value(s)
}

// Little-endian unsigned 32-bit read at p + off.
fn x11_read_u32_scratch(scratch: Int, p: Int, off: Int) -> Int {
    x11_read_byte_scratch(scratch, p, off) | (x11_read_byte_scratch(scratch, p, off + 1) << 8) |
        (x11_read_byte_scratch(scratch, p, off + 2) << 16) |
        (x11_read_byte_scratch(scratch, p, off + 3) << 24)
}

// Little-endian signed 32-bit read at p + off.
fn x11_read_i32_scratch(scratch: Int, p: Int, off: Int) -> Int {
    let v = x11_read_u32_scratch(scratch, p, off)
    if v >= 0x80000000 {
        // Local constant avoids the `literal - big_literal` ARM64 codegen bug.
        let two32: Int = 0x100000000
        return v - two32
    }
    v
}

// Little-endian unsigned 64-bit read at p + off (may be negative as an H Int;
// compare pointers with == / != only).
fn x11_read_u64_scratch(scratch: Int, p: Int, off: Int) -> Int {
    var v = 0
    var i = 0
    while i < 8 {
        let b = x11_read_byte_scratch(scratch, p, off + i)
        v = v | (b << (i * 8))
        i += 1
    }
    v
}

// Little-endian 64-bit write of `value` at p + off.
fn x11_write_u64(p: Int, off: Int, value: Int) -> Unit {
    var s = ""
    var i = 0
    while i < 8 {
        s = s + gfx_byte_char( (value >>(i * 8)) & 0xFF)
        i += 1
    }
    let r = memcpy(p + off, s, 8)
}

// Self-contained read helpers (allocate a temporary scratch window).
fn x11_ptr_read_byte(p: Int, off: Int) -> Int {
    let sc = malloc(8)
    let r = memset(sc, 0, 8)
    let v = x11_read_byte_scratch(sc, p, off)
    free(sc)
    v
}

fn x11_ptr_read_u32(p: Int, off: Int) -> Int {
    let sc = malloc(8)
    let r = memset(sc, 0, 8)
    let v = x11_read_u32_scratch(sc, p, off)
    free(sc)
    v
}

fn x11_ptr_read_i32(p: Int, off: Int) -> Int {
    let sc = malloc(8)
    let r = memset(sc, 0, 8)
    let v = x11_read_i32_scratch(sc, p, off)
    free(sc)
    v
}

fn x11_ptr_read_u64(p: Int, off: Int) -> Int {
    let sc = malloc(8)
    let r = memset(sc, 0, 8)
    let v = x11_read_u64_scratch(sc, p, off)
    free(sc)
    v
}

// --- Window handle ----------------------------------------------------------

struct X11Window {
    display: Int,
    window: Int,
    gc: Int,
    screen: Int,
    width: Int,
    height: Int,
    wm_delete: Int,
    event_buf: Int,
    scratch: Int,
    ascii_buf: Int,
    keysym_buf: Int,
    atom_buf: Int,
}

// Open the display and create a simple window of `w` x `h` pixels.
fn x11_open(title: String, w: Int, h: Int) -> Result<X11Window, String> {
    if w <= 0 || h <= 0 || w > 4096 || h > 4096 {
        return Result::Err("x11: invalid window size " + str(w) + "x" + str(h))
    }
    let dpy = XOpenDisplay(0)
    if dpy == 0 {
        return Result::Err("x11: cannot open display (is DISPLAY set and an X server running?)")
    }
    let screen = XDefaultScreen(dpy)
    let root = XRootWindow(dpy, screen)
    // XCreateSimpleWindow really takes 9 arguments; the trailing background
    // pixel is omitted (see x11_min.h) and unspecified until the first present.
    let win = XCreateSimpleWindow(dpy, root, 0, 0, w, h, 0, 0)
    if win == 0 {
        let c0 = XCloseDisplay(dpy)
        return Result::Err("x11: XCreateSimpleWindow failed")
    }
    let r1 = XStoreName(dpy, win, title)
    let r2 = XSelectInput(dpy, win, X11_EVENT_MASK)
    let gc = XCreateGC(dpy, win, 0, 0)
    if gc == 0 {
        let d0 = XDestroyWindow(dpy, win)
        let c0 = XCloseDisplay(dpy)
        return Result::Err("x11: XCreateGC failed")
    }
    let event_buf = x11_ptr_alloc(X11_EVENT_BUF_SIZE)
    let scratch = x11_ptr_alloc(16)
    let ascii_buf = x11_ptr_alloc(32)
    let keysym_buf = x11_ptr_alloc(16)
    let atom_buf = x11_ptr_alloc(16)
    let wm_delete = XInternAtom(dpy, "WM_DELETE_WINDOW", 0)
    x11_write_u64(atom_buf, 0, wm_delete)
    let r3 = XSetWMProtocols(dpy, win, atom_buf, 1)
    let r4 = XMapWindow(dpy, win)
    let r5 = XSync(dpy, 0)
    Result::Ok(X11Window {
            display: dpy,
            window: win,
            gc: gc,
            screen: screen,
            width: w,
            height: h,
            wm_delete: wm_delete,
            event_buf: event_buf,
            scratch: scratch,
            ascii_buf: ascii_buf,
            keysym_buf: keysym_buf,
            atom_buf: atom_buf,
        })
}

// Destroy the window and release X11/libc resources.
fn x11_close(win: X11Window) -> Unit {
    let dpy = win.display
    let r0 = XFreeGC(dpy, win.gc)
    let r1 = XDestroyWindow(dpy, win.window)
    let r2 = XCloseDisplay(dpy)
    x11_ptr_free(win.event_buf)
    x11_ptr_free(win.scratch)
    x11_ptr_free(win.ascii_buf)
    x11_ptr_free(win.keysym_buf)
    x11_ptr_free(win.atom_buf)
}

fn x11_set_title(win: X11Window, title: String) -> Unit {
    let r = XStoreName(win.display, win.window, title)
    let f = XFlush(win.display)
}

// Map an X11 KeySym to a logical gfx key code (see input.hy); -1 = ignore.
// Letters are normalized to uppercase so games can test 'A'..'Z' / 'W' etc.
fn x11_key_from_keysym(ks: Int) -> Int {
    if ks == 0xFF1B {
        return GFX_KEY_ESC
    }
    if ks == 0xFF0D || ks == 0xFF8D {
        return GFX_KEY_ENTER
    }
    if ks == 0xFF09 {
        return GFX_KEY_TAB
    }
    if ks == 0xFF08 {
        return GFX_KEY_BACKSPACE
    }
    if ks == 0xFF51 {
        return GFX_KEY_LEFT
    }
    if ks == 0xFF52 {
        return GFX_KEY_RIGHT
    }
    if ks == 0xFF53 {
        return GFX_KEY_UP
    }
    if ks == 0xFF54 {
        return GFX_KEY_DOWN
    }
    if ks == 0xFFE1 || ks == 0xFFE2 {
        return GFX_KEY_SHIFT
    }
    if ks == 0xFFE3 || ks == 0xFFE4 {
        return GFX_KEY_CTRL
    }
    if ks == 0xFFE9 || ks == 0xFFEA {
        return GFX_KEY_ALT
    }
    if ks == 0xFF50 {
        return GFX_KEY_HOME
    }
    if ks == 0xFF57 {
        return GFX_KEY_END
    }
    if ks == 0xFF55 {
        return GFX_KEY_PGUP
    }
    if ks == 0xFF56 {
        return GFX_KEY_PGDN
    }
    if ks == 32 {
        return GFX_KEY_SPACE
    }
    if ks >= 97 && ks <= 122 {
        return ks - 32
    }
    if ks >= 33 && ks <= 126 {
        return ks
    }
        -1
}

// Decode a non-key XEvent from raw memory (pointer motion, buttons, wheel,
// WM_DELETE_WINDOW ClientMessage, DestroyNotify).  Kept separate from Xlib so
// the event layout can be unit-tested with synthetic buffers.
fn x11_decode_event_basic(
    ev: Int, sc: Int, wm_delete: Int, etype: Int,
) -> Array<InputEvent> {
    var events: Array<InputEvent> = []
    if etype == X11_EVENT_BUTTON_PRESS || etype == X11_EVENT_BUTTON_RELEASE {
        let mx = x11_read_i32_scratch(sc, ev, X11_OFF_X)
        let my = x11_read_i32_scratch(sc, ev, X11_OFF_Y)
        let btn = x11_read_u32_scratch(sc, ev, X11_OFF_BUTTON)
        events.push(InputEvent::MouseMove(mx, my))
        if btn >= 1 && btn <= 3 {
            if etype == X11_EVENT_BUTTON_PRESS {
                events.push(InputEvent::MouseDown(btn))
            } else {
                events.push(InputEvent::MouseUp(btn))
            }
        } else if etype == X11_EVENT_BUTTON_PRESS {
            if btn == 4 {
                events.push(InputEvent::Wheel(1))
            } else if btn == 5 {
                events.push(InputEvent::Wheel(-1))
            }
        }
    } else if etype == X11_EVENT_MOTION_NOTIFY {
        let mx = x11_read_i32_scratch(sc, ev, X11_OFF_X)
        let my = x11_read_i32_scratch(sc, ev, X11_OFF_Y)
        events.push(InputEvent::MouseMove(mx, my))
    } else if etype == X11_EVENT_CLIENT_MESSAGE {
        let mtype = x11_read_u64_scratch(sc, ev, X11_OFF_MESSAGE_TYPE)
        let l0 = x11_read_u64_scratch(sc, ev, X11_OFF_DATA_L0)
        if mtype == wm_delete && l0 == wm_delete {
            events.push(InputEvent::Quit)
        }
    } else if etype == X11_EVENT_DESTROY_NOTIFY {
        events.push(InputEvent::Quit)
    }
    events
}

// Drain all pending X11 events (never blocks) and translate them into gfx
// input events.  WM_DELETE_WINDOW and DestroyNotify become InputEvent::Quit.
fn x11_poll_events(win: X11Window) -> Array<InputEvent> {
    var events: Array<InputEvent> = []
    let dpy = win.display
    let sc = win.scratch
    let ev = win.event_buf
    var guard = 0
    while XPending(dpy) > 0 && guard < 256 {
        guard += 1
        let r = XNextEvent(dpy, ev)
        let etype = x11_read_i32_scratch(sc, ev, X11_OFF_TYPE)
        if etype == X11_EVENT_KEY_PRESS || etype == X11_EVENT_KEY_RELEASE {
            let n = XLookupString(ev, win.ascii_buf, 15, win.keysym_buf, 0)
            let ks = x11_read_u32_scratch(sc, win.keysym_buf, 0)
            let key = x11_key_from_keysym(ks)
            if key >= 0 {
                if etype == X11_EVENT_KEY_PRESS {
                    events.push(InputEvent::KeyDown(key))
                } else {
                    events.push(InputEvent::KeyUp(key))
                }
            }
        } else {
            for e in x11_decode_event_basic(ev, sc, win.wm_delete, etype) {
                events.push(e)
            }
        }
    }
    events
}

// --- Presentation (replays GfxCmd lists with X11 primitives) ---------------

fn x11_fill_rect_clipped(
    win: X11Window, color: Int, x: Int, y: Int, rw: Int, rh: Int, cx0: Int, cy0: Int, cx1: Int,
    cy1: Int,
) -> Unit {
    if rw <= 0 || rh <= 0 {
        return
    }
    if ( (color >> 24) & 0xFF) == 0 {
        return
    }
    var x0 = x
    var y0 = y
    var x1 = x + rw
    var y1 = y + rh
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
        let r1 = XSetForeground(win.display, win.gc, color & 0xFFFFFF)
        let r2 = XFillRectangle(win.display, win.window, win.gc, x0, y0, x1 - x0, y1 - y0)
    }
}

fn x11_draw_line_clipped(
    win: X11Window, color: Int, lx0: Int, ly0: Int, lx1: Int, ly1: Int, cx0: Int, cy0: Int,
    cx1: Int, cy1: Int,
) -> Unit {
    if ( (color >> 24) & 0xFF) == 0 {
        return
    }
    let r1 = XSetForeground(win.display, win.gc, color & 0xFFFFFF)
    let inside = lx0 >= cx0 && lx0 < cx1 && ly0 >= cy0 && ly0 < cy1 && lx1 >= cx0 && lx1 < cx1 &&
        ly1 >= cy0 && ly1 < cy1
    if inside {
        let r2 = XDrawLine(win.display, win.window, win.gc, lx0, ly0, lx1, ly1)
        return
    }
    // Clipped path: walk Bresenham and draw only in-clip pixels.
    let dx = abs(lx1 - lx0)
    let dy = -abs(ly1 - ly0)
    let sx = if lx0 < lx1 { 1 } else {-1 }
    let sy = if ly0 < ly1 { 1 } else {-1 }
    var err = dx + dy
    var x = lx0
    var y = ly0
    loop {
        if x >= cx0 && x < cx1 && y >= cy0 && y < cy1 {
            let rp = XDrawPoint(win.display, win.window, win.gc, x, y)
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

fn x11_draw_text_clipped(
    win: X11Window, tx: Int, ty: Int, text: String, color: Int, scale: Int, cx0: Int, cy0: Int,
    cx1: Int, cy1: Int,
) -> Unit {
    if ( (color >> 24) & 0xFF) == 0 {
        return
    }
    var sc = scale
    if sc < 1 {
        sc = 1
    }
    let r1 = XSetForeground(win.display, win.gc, color & 0xFFFFFF)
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
        var row = 0
        while row < GFX_FONT_HEIGHT {
            let bits = gfx_font_row(glyph, row)
            if bits != 0 {
                let oy = ty + row * sc
                var col = 0
                while col < GFX_FONT_ADVANCE {
                    if ( (bits >>(7 - col)) & 1) == 1 {
                        x11_fill_rect_clipped(
                            win, color, ox + col * sc, oy, sc, sc, cx0, cy0, cx1, cy1,
                        )
                    }
                    col += 1
                }
            }
            row += 1
        }
        gx += 1
        ti += step
    }
}

fn x11_blit_fallback(
    win: X11Window, img: Image, sx: Int, sy: Int, sw: Int, sh: Int, dx: Int, dy: Int, cx0: Int,
    cy0: Int, cx1: Int, cy1: Int,
) -> Unit {
    if sw <= 0 || sh <= 0 {
        return
    }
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
    if sx1 > img.w {
        sx1 = img.w
    }
    if sy1 > img.h {
        sy1 = img.h
    }
    var yy = sy0
    while yy < sy1 {
        let oy = dy + (yy - sy)
        if oy >= cy0 && oy < cy1 {
            var xx = sx0
            while xx < sx1 {
                let ox = dx + (xx - sx)
                if ox >= cx0 && ox < cx1 {
                    let p = img.pixels[yy * img.w + xx]
                    if ( (p >> 24) & 0xFF) != 0 {
                        let r1 = XSetForeground(win.display, win.gc, p & 0xFFFFFF)
                        let r2 = XFillRectangle(win.display, win.window, win.gc, ox, oy, 1, 1)
                    }
                }
                xx += 1
            }
        }
        yy += 1
    }
}

fn x11_blit_scaled_fallback(
    win: X11Window, img: Image, sx: Int, sy: Int, sw: Int, sh: Int, dx: Int, dy: Int, dw: Int,
    dh: Int, cx0: Int, cy0: Int, cx1: Int, cy1: Int,
) -> Unit {
    if sw <= 0 || sh <= 0 || dw <= 0 || dh <= 0 {
        return
    }
    var ddy = 0
    while ddy < dh {
        let oy = dy + ddy
        if oy >= cy0 && oy < cy1 {
            let syy = sy + (ddy * sh) / dh
            if syy >= 0 && syy < img.h {
                var ddx = 0
                while ddx < dw {
                    let ox = dx + ddx
                    if ox >= cx0 && ox < cx1 {
                        let sxx = sx + (ddx * sw) / dw
                        if sxx >= 0 && sxx < img.w {
                            let p = img.pixels[syy * img.w + sxx]
                            if ( (p >> 24) & 0xFF) != 0 {
                                let r1 = XSetForeground(win.display, win.gc, p & 0xFFFFFF)
                                let r2 = XFillRectangle(win.display, win.window, win.gc, ox, oy, 1, 1)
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

// Present one frame: fill the window with `bg`, replay `cmds` (with clipping
// and the 8x8 font) and flush the X connection.
fn x11_present(win: X11Window, bg: Int, cmds: Array<GfxCmd>, images: Array<Image>) -> Unit {
    let dpy = win.display
    let w = win.width
    let h = win.height
    var cx0 = 0
    var cy0 = 0
    var cx1 = w
    var cy1 = h
    let r0 = XSetForeground(dpy, win.gc, bg & 0xFFFFFF)
    let r1 = XFillRectangle(dpy, win.window, win.gc, 0, 0, w, h)
    let nimg = images.len()
    for cmd in cmds {
        match cmd {
            GfxCmd::Clear(color) => {
                let r2 = XSetForeground(dpy, win.gc, color & 0xFFFFFF)
                let r3 = XFillRectangle(dpy, win.window, win.gc, 0, 0, w, h)
            }
            GfxCmd::FillRect(fx, fy, fw, fh, color) => {
                x11_fill_rect_clipped(win, color, fx, fy, fw, fh, cx0, cy0, cx1, cy1)
            }
            GfxCmd::DrawRect(rx, ry, rw, rh, color) => {
                x11_fill_rect_clipped(win, color, rx, ry, rw, 1, cx0, cy0, cx1, cy1)
                x11_fill_rect_clipped(win, color, rx, ry + rh - 1, rw, 1, cx0, cy0, cx1, cy1)
                x11_fill_rect_clipped(win, color, rx, ry, 1, rh, cx0, cy0, cx1, cy1)
                x11_fill_rect_clipped(win, color, rx + rw - 1, ry, 1, rh, cx0, cy0, cx1, cy1)
            }
            GfxCmd::DrawLine(lx0, ly0, lx1, ly1, color) => {
                x11_draw_line_clipped(win, color, lx0, ly0, lx1, ly1, cx0, cy0, cx1, cy1)
            }
            GfxCmd::DrawPixel(px_, py_, color) => {
                x11_fill_rect_clipped(win, color, px_, py_, 1, 1, cx0, cy0, cx1, cy1)
            }
            GfxCmd::Blit(img, sx, sy, sw, sh, dx, dy) => {
                if img >= 0 && img < nimg {
                    x11_blit_fallback(win, images[img], sx, sy, sw, sh, dx, dy, cx0, cy0, cx1, cy1)
                }
            }
            GfxCmd::BlitScaled(img, sx, sy, sw, sh, dx, dy, dw, dh) => {
                if img >= 0 && img < nimg {
                    x11_blit_scaled_fallback(
                        win, images[img], sx, sy, sw, sh, dx, dy, dw, dh, cx0, cy0, cx1, cy1,
                    )
                }
            }
            GfxCmd::Text(tx, ty, text, color, scale) => {
                x11_draw_text_clipped(win, tx, ty, text, color, scale, cx0, cy0, cx1, cy1)
            }
            GfxCmd::SetClip(sx, sy, sw, sh) => {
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
    let rf = XFlush(dpy)
}
