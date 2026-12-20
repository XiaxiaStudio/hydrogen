// Windows window/present/input backend for the Hydrogen gfx library, built on
// the pure-H Win32 FFI (win32_ffi.windows.hy + cptr.hy) and Win64 FFI runtime.
//
// Window: User32 RegisterClassExW / CreateWindowExW / ShowWindow / UpdateWindow
//         / PeekMessageW / TranslateMessage / DispatchMessageW / GetDC /
//         ReleaseDC / SetWindowTextW; the WndProc itself is a native Win64
//         thunk emitted by the compiler runtime (h_win_wndproc_addr(), see
//         docs/WINDOWS_BACKEND.md §14) because H's C FFI has no callbacks.
// Present: GDI32 CreateDIBSection (32bpp top-down) + CreateCompatibleDC +
//         SelectObject + BitBlt; the software Canvas is copied 2 pixels per
//         8-byte store into the DIB bits, so interactive frames are
//         pixel-identical to the headless renderer (alpha ignored by GDI).
// Input:  GetAsyncKeyState polling (letters/digits/arrows/special keys),
//         GetCursorPos + ScreenToClient for the mouse, left/middle/right
//         buttons; WM_CLOSE/WM_DESTROY from the thunk posts WM_QUIT which
//         PeekMessageW delivers as InputEvent::Quit.  No wheel / IME / key
//         repeat (see docs/GAME_DEV.md, Windows limitations).
//
// Platform-gated: win32_ffi.windows.hy becomes zero-returning stubs on Linux
// targets, so this module compiles everywhere; win32_available() returns false
// there and the portable backend (backend.hy) selects X11/ALSA instead.
//
// Linked with (x86_64-windows only):
//   --include stdlib/gfx/win32_min.h --link kernel32 --link user32 \
//   --link gdi32 --link winmm
import "gfx.hy"
import "win32_ffi.windows.hy"

// ---------------------------------------------------------------------------
// Win32 constants (windows.h / winuser.h / wingdi.h)
// ---------------------------------------------------------------------------
const WIN32_CLASS_NAME: String = "HydrogenGfxWindowClass"
// WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX (fixed client size).
const WIN32_WINDOW_STYLE: Int = 0x00CA0000
const WIN32_SW_SHOW: Int = 5
const WIN32_CS_HREDRAW_VREDRAW: Int = 3
const WIN32_WS_EX_LEFT: Int = 0
const WIN32_CW_USEDEFAULT: Int = 0x80000000
const WIN32_IDC_ARROW: Int = 32512
const WIN32_PM_REMOVE: Int = 1
const WIN32_WM_QUIT: Int = 0x0012
const WIN32_DIB_RGB_COLORS: Int = 0
const WIN32_SRCCOPY: Int = 0x00CC0020
const WIN32_VK_LBUTTON: Int = 0x01
const WIN32_VK_RBUTTON: Int = 0x02
const WIN32_VK_MBUTTON: Int = 0x04
const WIN32_STATE_BYTES: Int = 4096
const WIN32_STATE_MOUSE_X: Int = 2048
const WIN32_STATE_MOUSE_Y: Int = 2056
const WIN32_STATE_BUTTONS: Int = 2064 // 3 x 8-byte slots

// ---------------------------------------------------------------------------
// Raw memory helpers (little-endian x86-64; Int addresses from malloc)
// ---------------------------------------------------------------------------
// Allocate `n` zeroed bytes plus 8 bytes of tail padding (the byte helpers
// below use aligned 8-byte read-modify-write words).  Returns 0 on OOM.
fn win32_alloc_zero(n: Int) -> Int {
    let p = malloc(n + 8)
    if p == 0 {
        return 0
    }
    let r = memset(p, 0, n + 8)
    p
}

fn win32_w64(p: Int, off: Int, v: Int) -> Unit {
    unsafe {
        let q: *mut Int = (p + off) as *mut Int
        q.write_volatile(v)
    }
}

fn win32_r64(p: Int, off: Int) -> Int {
    unsafe {
        let q: *const Int = (p + off) as *const Int
        q.read_volatile()
    }
}

// Byte read/write inside an 8-byte-aligned word (p must be 8-byte aligned,
// as malloc'd buffers are; the 8-byte span always stays inside the padded
// allocation).  Works for arbitrary byte values 0..255.
fn win32_r8(p: Int, off: Int) -> Int {
    let aligned = off - (off & 7)
    let v = win32_r64(p, aligned)
    (v >>( (off & 7) * 8)) & 0xFF
}

fn win32_w8(p: Int, off: Int, v: Int) -> Unit {
    let aligned = off - (off & 7)
    let shift = (off & 7) * 8
    let old = win32_r64(p, aligned)
    let mask = 0xFF << shift
    let cleared = old ^ (old & mask)
    win32_w64(p, aligned, cleared | ( (v & 0xFF) << shift))
}

// Sign-extend the low 32 bits of `v` (Win32 LONG).
fn win32_i32(v: Int) -> Int {
    let low = v & 0xFFFFFFFF
    if low >= 0x80000000 {
        let two32: Int = 0x100000000
        return low - two32
    }
    low
}

// True on x86_64-windows (GetTickCount() is a real kernel32 call there; the
// platform-gated stub returns 0 on Linux targets).
fn win32_available() -> Bool {
    GetTickCount() != 0
}

// Win32 error text for the last failed call ("error N").
fn win32_last_error_text() -> String {
    "error " + str(GetLastError())
}

// ---------------------------------------------------------------------------
// UTF-8 -> UTF-16 (wide) string buffer via MultiByteToWideChar(CP_UTF8)
// ---------------------------------------------------------------------------
// Returns a malloc'd NUL-terminated UTF-16LE buffer, or 0 on failure.
fn win32_wide_alloc(s: String) -> Int {
    let need = MultiByteToWideChar(65001, 0, s,-1, 0, 0)
    if need <= 0 {
        return 0
    }
    let buf = win32_alloc_zero(need * 2)
    if buf == 0 {
        return 0
    }
    let got = MultiByteToWideChar(65001, 0, s,-1, buf, need)
    if got <= 0 {
        free(buf)
        return 0
    }
    buf
}

fn win32_wide_free(buf: Int) -> Unit {
    if buf != 0 {
        free(buf)
    }
}

// UTF-16 code unit `i` of a wide buffer (for diagnostics and the self-test).
fn win32_wide_at(buf: Int, i: Int) -> Int {
    win32_r8(buf, i * 2) | (win32_r8(buf, i * 2 + 1) << 8)
}

// ---------------------------------------------------------------------------
// Key mapping (Windows virtual-key code -> logical gfx key, see input.hy)
// ---------------------------------------------------------------------------
fn win32_key_from_vk(vk: Int) -> Int {
    if vk == 0x1B {
        return GFX_KEY_ESC
    }
    if vk == 0x0D {
        return GFX_KEY_ENTER
    }
    if vk == 0x09 {
        return GFX_KEY_TAB
    }
    if vk == 0x08 {
        return GFX_KEY_BACKSPACE
    }
    if vk == 0x20 {
        return GFX_KEY_SPACE
    }
    if vk == 0x25 {
        return GFX_KEY_LEFT
    }
    if vk == 0x27 {
        return GFX_KEY_RIGHT
    }
    if vk == 0x26 {
        return GFX_KEY_UP
    }
    if vk == 0x28 {
        return GFX_KEY_DOWN
    }
    if vk == 0x10 {
        return GFX_KEY_SHIFT
    }
    if vk == 0x11 {
        return GFX_KEY_CTRL
    }
    if vk == 0x12 {
        return GFX_KEY_ALT
    }
    if vk == 0x24 {
        return GFX_KEY_HOME
    }
    if vk == 0x23 {
        return GFX_KEY_END
    }
    if vk == 0x21 {
        return GFX_KEY_PGUP
    }
    if vk == 0x22 {
        return GFX_KEY_PGDN
    }
    if vk >= 0x30 && vk <= 0x39 {
        return vk
    }
    if vk >= 0x41 && vk <= 0x5A {
        return vk
    }
        -1
}

// Virtual-key codes polled every frame (order defines event order).
fn win32_vk_list() -> Array<Int> {
    var vks: Array<Int> = [
        0x25, 0x26, 0x27, 0x28, 0x1B, 0x0D, 0x09, 0x08, 0x20, 0x10, 0x11, 0x12, 0x24, 0x23, 0x21,
        0x22,
    ]
    var d = 0x30
    while d <= 0x39 {
        vks.push(d)
        d += 1
    }
    var c = 0x41
    while c <= 0x5A {
        vks.push(c)
        c += 1
    }
    vks
}

// ---------------------------------------------------------------------------
// Window handle (copies share the same native resources; close once)
// ---------------------------------------------------------------------------
struct Win32Window {
    hwnd: Int,
    hinst: Int,
    memdc: Int,
    hbitmap: Int,
    old_bitmap: Int,
    bits: Int,
    width: Int,
    height: Int,
    class_wide: Int,
    wc_buf: Int,
    msg_buf: Int,
    state_buf: Int,
    pt_buf: Int,
}

fn win32_dummy() -> Win32Window {
    Win32Window {
        hwnd: 0,
        hinst: 0,
        memdc: 0,
        hbitmap: 0,
        old_bitmap: 0,
        bits: 0,
        width: 0,
        height: 0,
        class_wide: 0,
        wc_buf: 0,
        msg_buf: 0,
        state_buf: 0,
        pt_buf: 0,
    }
}

fn win32_release_buffers(
    wc_buf: Int, msg_buf: Int, state_buf: Int, pt_buf: Int, class_wide: Int,
) -> Unit {
    if wc_buf != 0 {
        free(wc_buf)
    }
    if msg_buf != 0 {
        free(msg_buf)
    }
    if state_buf != 0 {
        free(state_buf)
    }
    if pt_buf != 0 {
        free(pt_buf)
    }
    if class_wide != 0 {
        free(class_wide)
    }
}

// Create the window class, window, memory DC and 32bpp top-down DIB section.
// Returns a clear Err (never panics) when User32/GDI32 fails (e.g. no window
// station, invalid size, out of memory).
fn win32_open(title: String, w: Int, h: Int) -> Result<Win32Window, String> {
    if w <= 0 || h <= 0 || w > 4096 || h > 4096 {
        return Result::Err("win32: invalid window size " + str(w) + "x" + str(h))
    }
    let hinst = GetModuleHandleW(0)
    if hinst == 0 {
        return Result::Err("win32: GetModuleHandleW failed (" + win32_last_error_text() + ")")
    }
    let class_wide = win32_wide_alloc(WIN32_CLASS_NAME)
    if class_wide == 0 {
        return Result::Err("win32: cannot encode window class name")
    }
    let wc = win32_alloc_zero(80)
    let msg_buf = win32_alloc_zero(64)
    let state_buf = win32_alloc_zero(WIN32_STATE_BYTES)
    let pt_buf = win32_alloc_zero(16)
    if wc == 0 || msg_buf == 0 || state_buf == 0 || pt_buf == 0 {
        win32_release_buffers(wc, msg_buf, state_buf, pt_buf, class_wide)
        return Result::Err("win32: out of memory")
    }
    let wndproc = h_win_wndproc_addr()
    let cursor = LoadCursorW(0, WIN32_IDC_ARROW)
    // WNDCLASSEXW (80 bytes on x64):
    //   0 cbSize(4) | style(4)
    //   8 lpfnWndProc        16 cbClsExtra(4)|cbWndExtra(4)
    //  24 hInstance          32 hIcon        40 hCursor
    //  48 hbrBackground      56 lpszMenuName 64 lpszClassName
    //  72 hIconSm
    win32_w64(wc, 0, 80 | (WIN32_CS_HREDRAW_VREDRAW << 32))
    win32_w64(wc, 8, wndproc)
    win32_w64(wc, 24, hinst)
    win32_w64(wc, 40, cursor)
    win32_w64(wc, 64, class_wide)
    let atom = RegisterClassExW(wc)
    if (atom & 0xFFFF) == 0 {
        let err = win32_last_error_text()
        win32_release_buffers(wc, msg_buf, state_buf, pt_buf, class_wide)
        return Result::Err("win32: RegisterClassExW failed (" + err + ")")
    }
    // Size the outer window so the client area is exactly w x h pixels.
    let rect = win32_alloc_zero(16)
    if rect == 0 {
        let r = UnregisterClassW(class_wide, hinst)
        win32_release_buffers(wc, msg_buf, state_buf, pt_buf, class_wide)
        return Result::Err("win32: out of memory")
    }
    win32_w64(rect, 8, w | (h << 32))
    let ar = AdjustWindowRectEx(rect, WIN32_WINDOW_STYLE, 0, WIN32_WS_EX_LEFT)
    let r0 = win32_r64(rect, 0)
    let r1 = win32_r64(rect, 8)
    let outer_w = win32_i32(r1 & 0xFFFFFFFF) - win32_i32(r0 & 0xFFFFFFFF)
    let outer_h = win32_i32( (r1 >> 32) & 0xFFFFFFFF) - win32_i32( (r0 >> 32) & 0xFFFFFFFF)
    free(rect)
    let title_wide = win32_wide_alloc(title)
    if title_wide == 0 {
        let r = UnregisterClassW(class_wide, hinst)
        win32_release_buffers(wc, msg_buf, state_buf, pt_buf, class_wide)
        return Result::Err("win32: cannot encode window title")
    }
    let hwnd = CreateWindowExW(WIN32_WS_EX_LEFT, class_wide, title_wide, WIN32_WINDOW_STYLE,
        WIN32_CW_USEDEFAULT, WIN32_CW_USEDEFAULT, outer_w, outer_h, 0, 0, hinst, 0)
    if hwnd == 0 {
        let err = win32_last_error_text()
        win32_wide_free(title_wide)
        let r = UnregisterClassW(class_wide, hinst)
        win32_release_buffers(wc, msg_buf, state_buf, pt_buf, class_wide)
        return Result::Err("win32: CreateWindowExW failed (" + err + ")")
    }
    win32_wide_free(title_wide)
    let shown = ShowWindow(hwnd, WIN32_SW_SHOW)
    let upd = UpdateWindow(hwnd)
    let hdc = GetDC(hwnd)
    if hdc == 0 {
        let err = win32_last_error_text()
        let r = DestroyWindow(hwnd)
        let r2 = UnregisterClassW(class_wide, hinst)
        win32_release_buffers(wc, msg_buf, state_buf, pt_buf, class_wide)
        return Result::Err("win32: GetDC failed (" + err + ")")
    }
    // BITMAPINFOHEADER (40 bytes): biSize=40, biWidth=w, biHeight=-h (top-down),
    // biPlanes=1, biBitCount=32, biCompression=BI_RGB(0), rest 0.
    let bmi = win32_alloc_zero(48)
    let bits_slot = win32_alloc_zero(8)
    if bmi == 0 || bits_slot == 0 {
        if bmi != 0 {
            free(bmi)
        }
        if bits_slot != 0 {
            free(bits_slot)
        }
        let rdc = ReleaseDC(hwnd, hdc)
        let r = DestroyWindow(hwnd)
        let r2 = UnregisterClassW(class_wide, hinst)
        win32_release_buffers(wc, msg_buf, state_buf, pt_buf, class_wide)
        return Result::Err("win32: out of memory")
    }
    let neg_h = 0x100000000 - h
    win32_w64(bmi, 0, 40 | (w << 32))
    win32_w64(bmi, 8, (neg_h & 0xFFFFFFFF) | (1 << 32) | (32 << 48))
    let hbitmap = CreateDIBSection(hdc, bmi, WIN32_DIB_RGB_COLORS, bits_slot, 0, 0)
    let bits = win32_r64(bits_slot, 0)
    free(bmi)
    free(bits_slot)
    if hbitmap == 0 || bits == 0 {
        let err = win32_last_error_text()
        let rdc = ReleaseDC(hwnd, hdc)
        let r = DestroyWindow(hwnd)
        let r2 = UnregisterClassW(class_wide, hinst)
        win32_release_buffers(wc, msg_buf, state_buf, pt_buf, class_wide)
        return Result::Err("win32: CreateDIBSection failed (" + err + ")")
    }
    let memdc = CreateCompatibleDC(hdc)
    if memdc == 0 {
        let err = win32_last_error_text()
        let rdc = ReleaseDC(hwnd, hdc)
        let rdo = DeleteObject(hbitmap)
        let r = DestroyWindow(hwnd)
        let r2 = UnregisterClassW(class_wide, hinst)
        win32_release_buffers(wc, msg_buf, state_buf, pt_buf, class_wide)
        return Result::Err("win32: CreateCompatibleDC failed (" + err + ")")
    }
    let old_bitmap = SelectObject(memdc, hbitmap)
    let rdc = ReleaseDC(hwnd, hdc)
    if old_bitmap == 0 {
        let err = win32_last_error_text()
        let rd = DeleteDC(memdc)
        let rdo = DeleteObject(hbitmap)
        let r = DestroyWindow(hwnd)
        let r2 = UnregisterClassW(class_wide, hinst)
        win32_release_buffers(wc, msg_buf, state_buf, pt_buf, class_wide)
        return Result::Err("win32: SelectObject failed (" + err + ")")
    }
    Result::Ok(Win32Window {
            hwnd: hwnd,
            hinst: hinst,
            memdc: memdc,
            hbitmap: hbitmap,
            old_bitmap: old_bitmap,
            bits: bits,
            width: w,
            height: h,
            class_wide: class_wide,
            wc_buf: wc,
            msg_buf: msg_buf,
            state_buf: state_buf,
            pt_buf: pt_buf,
        })
}

// Destroy the window and free every native/H buffer (idempotent on a zeroed
// handle; call once).
fn win32_close(win: Win32Window) -> Unit {
    if win.hwnd != 0 {
        if win.memdc != 0 {
            if win.old_bitmap != 0 {
                let r0 = SelectObject(win.memdc, win.old_bitmap)
            }
            if win.hbitmap != 0 {
                let r1 = DeleteObject(win.hbitmap)
            }
            let r2 = DeleteDC(win.memdc)
        }
        let r3 = DestroyWindow(win.hwnd)
        if win.class_wide != 0 {
            let r4 = UnregisterClassW(win.class_wide, win.hinst)
        }
    }
    win32_release_buffers(win.wc_buf, win.msg_buf, win.state_buf, win.pt_buf, win.class_wide)
}

fn win32_set_title(win: Win32Window, title: String) -> Unit {
    if win.hwnd == 0 {
        return
    }
    let wide = win32_wide_alloc(title)
    if wide == 0 {
        return
    }
    let r = SetWindowTextW(win.hwnd, wide)
    win32_wide_free(wide)
}

// Copy one Canvas (RGBA8888 0xAARRGGBB Ints) into the 32bpp top-down DIB and
// BitBlt it to the window.  Two pixels are packed into each 8-byte store; the
// alpha byte is masked off (GDI 32bpp BI_RGB ignores it).
fn win32_present_canvas(win: Win32Window, canvas: Canvas) -> Unit {
    if win.hwnd == 0 || win.bits == 0 {
        return
    }
    let n = canvas.w * canvas.h
    if n <= 0 || canvas.w != win.width || canvas.h != win.height {
        return
    }
    let px = canvas.pixels
    unsafe {
        let bits: *mut Int = win.bits as *mut Int
        let pairs = n / 2
        var i = 0
        while i < pairs {
            let a = px[i * 2] & 0x00FFFFFF
            let b = px[i * 2 + 1] & 0x00FFFFFF
            bits.add(i).write_volatile(a | (b << 32))
            i += 1
        }
    }
    if n % 2 == 1 {
        // Odd pixel count: write the last 4 bytes (BGRA) with memcpy.
        let v = px[n - 1] & 0x00FFFFFF
        let s = gfx_byte_char(v & 0xFF) + gfx_byte_char( (v >> 8) & 0xFF) +
            gfx_byte_char( (v >> 16) & 0xFF) + gfx_byte_char(0)
        let r = memcpy(win.bits + (n - 1) * 4, s, 4)
    }
    let hdc = GetDC(win.hwnd)
    if hdc == 0 {
        return
    }
    let r = BitBlt(hdc, 0, 0, win.width, win.height, win.memdc, 0, 0, WIN32_SRCCOPY)
    let r2 = ReleaseDC(win.hwnd, hdc)
}

// Render `cmds` into a software Canvas (identical pixels to the headless
// renderer) and present it.
fn win32_present(win: Win32Window, bg: Int, cmds: Array<GfxCmd>, images: Array<Image>) -> Unit {
    if win.hwnd == 0 {
        return
    }
    let canvas = gfx_render(win.width, win.height, bg, cmds, images)
    win32_present_canvas(win, canvas)
}

// Drain pending window messages (up to 256): PeekMessageW/TranslateMessage/
// DispatchMessageW.  Returns true when WM_QUIT was received (posted by the
// WndProc thunk on WM_CLOSE/WM_DESTROY, i.e. the window manager close button).
fn win32_pump_messages(win: Win32Window) -> Bool {
    if win.hwnd == 0 {
        return false
    }
    let msg_buf = win.msg_buf
    var guard = 0
    while guard < 256 {
        guard += 1
        let r = PeekMessageW(msg_buf, 0, 0, 0, WIN32_PM_REMOVE)
        if r == 0 {
            return false
        }
        let mtype = win32_r64(msg_buf, 8) & 0xFFFFFFFF
        if mtype == WIN32_WM_QUIT {
            return true
        }
        let tr = TranslateMessage(msg_buf)
        let dr = DispatchMessageW(msg_buf)
    }
    false
}

// Post WM_CLOSE to the window: the same path as the window manager's close
// button (WndProc thunk -> DestroyWindow -> WM_DESTROY -> PostQuitMessage).
// Intended for tests/tooling and scripted shutdown.
fn win32_request_close(win: Win32Window) -> Unit {
    if win.hwnd != 0 {
        let r = PostMessageW(win.hwnd, 0x0010, 0, 0)
    }
}

// Poll pending window messages (up to 256) and asynchronous keyboard/mouse
// state.  WM_QUIT (posted by the WndProc thunk on WM_CLOSE/WM_DESTROY) becomes
// InputEvent::Quit.  Key/button edge state lives in the C-side state buffer so
// it persists across Win32Window value copies.
fn win32_poll_events(win: Win32Window) -> Array<InputEvent> {
    var events: Array<InputEvent> = []
    if win.hwnd == 0 {
        return events
    }
    if win32_pump_messages(win) {
        events.push(InputEvent::Quit)
    }
    let state = win.state_buf
    // Keyboard: poll every mapped virtual key, emit edges against saved state.
    let vks = win32_vk_list()
    for vk in vks {
        let key = win32_key_from_vk(vk)
        if key < 0 {
            continue
        }
        let st = GetAsyncKeyState(vk)
        let down = (st & 0x8000) != 0
        let was = win32_r8(state, key) != 0
        if down && !was {
            events.push(InputEvent::KeyDown(key))
            win32_w8(state, key, 1)
        } else if !down && was {
            events.push(InputEvent::KeyUp(key))
            win32_w8(state, key, 0)
        }
    }
    // Mouse position (client coordinates).
    let pt_buf = win.pt_buf
    let got = GetCursorPos(pt_buf)
    if got != 0 {
        let rel = ScreenToClient(win.hwnd, pt_buf)
        let xy = win32_r64(pt_buf, 0)
        let mx = win32_i32(xy & 0xFFFFFFFF)
        let my = win32_i32( (xy >> 32) & 0xFFFFFFFF)
        let old_x = win32_i32(win32_r64(state, WIN32_STATE_MOUSE_X) & 0xFFFFFFFF)
        let old_y = win32_i32(win32_r64(state, WIN32_STATE_MOUSE_Y) & 0xFFFFFFFF)
        if mx != old_x || my != old_y {
            events.push(InputEvent::MouseMove(mx, my))
            win32_w64(state, WIN32_STATE_MOUSE_X, mx & 0xFFFFFFFF)
            win32_w64(state, WIN32_STATE_MOUSE_Y, my & 0xFFFFFFFF)
        }
    }
    // Mouse buttons: VK_LBUTTON -> 1 (left), VK_MBUTTON -> 2, VK_RBUTTON -> 3.
    var buttons: Array<Int> = [WIN32_VK_LBUTTON, WIN32_VK_MBUTTON, WIN32_VK_RBUTTON]
    var b = 0
    while b < buttons.len() {
        let btn = b + 1
        let st = GetAsyncKeyState(buttons[b])
        let down = (st & 0x8000) != 0
        let off = WIN32_STATE_BUTTONS + b * 8
        let was = win32_r64(state, off) != 0
        if down && !was {
            events.push(InputEvent::MouseDown(btn))
            win32_w64(state, off, 1)
        } else if !down && was {
            events.push(InputEvent::MouseUp(btn))
            win32_w64(state, off, 0)
        }
        b += 1
    }
    events
}
