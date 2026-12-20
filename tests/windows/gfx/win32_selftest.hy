// Windows W5 gfx backend self-test: deterministic pure-H backend checks plus
// one real window (RegisterClassExW/CreateWindowExW/DIB/BitBlt/poll/close).
//
// Build (x86_64-windows, run on real Windows):
//   ./build/hydrogen build tests/windows/gfx/win32_selftest.hy \
//       --target=x86_64-windows -o selftest.exe \
//       --include stdlib/gfx/win32_min.h --link kernel32 --link user32 \
//       --link gdi32 --link winmm
//
// Every printed line is deterministic (no real keyboard/mouse state is
// printed; that is hardware_probe.hy).  Window creation succeeds in a normal
// desktop and in OpenSSH/Session 0 (hidden window station); if User32 fails a
// clean `window: err=...` line is printed instead.
import "../../../stdlib/gfx/gfx.hy"
import "../../../stdlib/gfx/backend.hy"

fn main() -> Int {
    // Platform selection: the Win32 backend is active on x86_64-windows.
    println("platform: windows={} available={}", gfx_backend_is_windows(), win32_available())

    // Raw pointer helpers (unsafe/raw-pointer/layout slice on Windows).
    let p = win32_alloc_zero(32)
    win32_w64(p, 0, 0x1122334455667788)
    win32_w64(p, 8, 0x0A0B0C0D0E0F1011)
    win32_w8(p, 16, 0x5A)
    println("mem: u64={} u64b={} u8={} i32neg={}", gfx_hex64(win32_r64(p, 0)),
        gfx_hex64(win32_r64(p, 8)), win32_r8(p, 16), win32_i32(0xFFFFFFFE))
    free(p)

    // UTF-8 -> UTF-16 (MultiByteToWideChar, CP_UTF8): "Hi" -> 0x48 0x69 NUL.
    let w = win32_wide_alloc("Hi")
    println("wide: units={} {} {} nul={}", win32_wide_at(w, 0), win32_wide_at(w, 1),
        win32_wide_at(w, 2), win32_wide_at(w, 2) == 0)
    win32_wide_free(w)

    // Virtual-key -> logical gfx key mapping.
    let vks = [0x1B, 0x0D, 0x09, 0x08, 0x20, 0x25, 0x26, 0x27, 0x28, 0x10, 0x11, 0x12, 0x24, 0x23,
        0x21, 0x22, 0x41, 0x5A, 0x30, 0x39, 0x70]
    for vk in vks {
        println("vk 0x{} -> {}", gfx_hex64(vk), win32_key_from_vk(vk))
    }

    // kernel32 basics.
    println("kernel: tick={} hinst={}", GetTickCount() != 0, GetModuleHandleW(0) != 0)

    // Real window: create, present a Canvas into the DIB, verify the copied
    // pixels, drain messages, rename, close via WM_CLOSE (WndProc thunk ->
    // DestroyWindow -> WM_DESTROY -> PostQuitMessage -> WM_QUIT).
    match gfx_window_open("hydrogen win32 selftest", 64, 48) {
        Result::Ok(win) => {
            println("window: ok kind={} size={}x{}", win.kind, win.win32.width, win.win32.height)
            var cmds: Array<GfxCmd> = []
            cmds.push(gfx_draw_rect(0, 0, 64, 48, GFX_WHITE))
            cmds.push(gfx_text(4, 20, "Hi", GFX_YELLOW, 1))
            cmds.push(gfx_fill_rect(0, 0, 2, 1, 0xFF102030))
            var imgs: Array<Image> = []
            let canvas = gfx_render(64, 48, GFX_BLACK, cmds, imgs)
            win32_present_canvas(win.win32, canvas)
            let b0 = win32_r64(win.win32.bits, 0)
            println("dib: b0={} ok={} hash={}", gfx_hex64(b0),
                (b0 & 0xFFFFFFFF) == 0x102030 && ( (b0 >> 32) & 0xFFFFFFFF) == 0x102030,
                gfx_hex64(canvas.hash() & 0x7FFFFFFFFFFFFFFF))
            println("pump: clean_before={}", win32_pump_messages(win.win32))
            gfx_window_set_title(win, "hydrogen win32 selftest (renamed)")
            win32_request_close(win.win32)
            println("close: quit={} quit_again={}", win32_pump_messages(win.win32),
                win32_pump_messages(win.win32))
            gfx_window_close(win)
        }
        Result::Err(e) => {
            println("window: err={}", e)
        }
    }

    // x11_ffi.linux.hy is platform-gated: on Windows its externs are
    // zero-returning stubs, so x11_open() fails cleanly (no panic, no DLL).
    match x11_open("n/a", 16, 16) {
        Result::Ok(_) => println("x11: unexpectedly opened"),
        Result::Err(e) => println("x11: err={}", e),
    }
    0
}
