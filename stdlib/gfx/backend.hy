// Portable gfx window/audio backend (W5): one API for the three example games
// (and any pure-H gfx program) that selects the native backend at run time:
//
//   * x86_64-windows: User32/GDI32 window + WinMM audio (win32.hy, winmm.hy);
//   * Linux targets:  X11 window + ALSA audio (x11.hy, alsa.hy);
//   * ARM64 native / x86_64-linux runs: X11/ALSA as well; the Win32 modules
//     compile to zero-returning stubs because win32_ffi.windows.hy is
//     platform-gated, and `win32_available()` is false there.
//
// Headless mode never calls any of these functions: no window is created and
// no audio device is opened unless the program asks for `--interactive` /
// `--audio`.
import "gfx.hy"
import "x11.hy"
import "alsa.hy"
import "win32.hy"
import "winmm.hy"

// Window handle: `kind` 0 = X11, 1 = Win32; the unused backend holds a zeroed
// dummy handle.  Copies share the native window (close once).
struct GfxWindow {
    kind: Int,
    x11: X11Window,
    win32: Win32Window,
}

// Audio output handle: `kind` 0 = ALSA, 1 = WinMM (waveOut or null sink).
struct GfxAudioOut {
    kind: Int,
    open: Bool,
    rate: Int,
    alsa: AlsaOut,
    win: WinAudioOut,
}

// True on a real Windows target (the Windows backend is active).
fn gfx_backend_is_windows() -> Bool {
    win32_available()
}

fn gfx_window_open(title: String, w: Int, h: Int) -> Result<GfxWindow, String> {
    if win32_available() {
        match win32_open(title, w, h) {
            Result::Ok(w32) => {
                Result::Ok(GfxWindow { kind: 1, x11: x11_dummy(), win32: w32 })
            }
            Result::Err(e) => Result::Err(e),
        }
    } else {
        match x11_open(title, w, h) {
            Result::Ok(xw) => {
                Result::Ok(GfxWindow { kind: 0, x11: xw, win32: win32_dummy() })
            }
            Result::Err(e) => Result::Err(e),
        }
    }
}

fn gfx_window_poll(win: GfxWindow) -> Array<InputEvent> {
    if win.kind == 1 {
        win32_poll_events(win.win32)
    } else {
        x11_poll_events(win.x11)
    }
}

fn gfx_window_present(
    win: GfxWindow, bg: Int, cmds: Array<GfxCmd>, images: Array<Image>,
) -> Unit {
    if win.kind == 1 {
        let canvas = gfx_render(win.win32.width, win.win32.height, bg, cmds, images)
        win32_present_canvas(win.win32, canvas)
    } else {
        x11_present(win.x11, bg, cmds, images)
    }
}

fn gfx_window_close(win: GfxWindow) -> Unit {
    if win.kind == 1 {
        win32_close(win.win32)
    } else {
        x11_close(win.x11)
    }
}

fn gfx_window_set_title(win: GfxWindow, title: String) -> Unit {
    if win.kind == 1 {
        win32_set_title(win.win32, title)
    } else {
        x11_set_title(win.x11, title)
    }
}

// ---------------------------------------------------------------------------
// Portable audio output
// ---------------------------------------------------------------------------

fn gfx_audio_off_value() -> GfxAudioOut {
    GfxAudioOut {
        kind: 0,
        open: false,
        rate: 0,
        alsa: AlsaOut { pcm: 0, rate: 0 },
        win: winmm_dummy(),
    }
}

// Open the audio output.  On Windows: "default" = WAVE_MAPPER, "null" = the
// built-in null sink (no device), numeric = waveOut device id.  On Linux:
// ALSA device names ("default", "null", ...).  Returns a clear Err (never
// panics) when the device is unavailable.
fn gfx_audio_open(device: String, rate: Int, latency_ms: Int) -> Result<GfxAudioOut, String> {
    if win32_available() {
        match winmm_open(device, rate) {
            Result::Ok(w) => {
                Result::Ok(GfxAudioOut {
                        kind: 1,
                        open: true,
                        rate: w.rate,
                        alsa: AlsaOut { pcm: 0, rate: 0 },
                        win: w,
                    })
            }
            Result::Err(e) => Result::Err(e),
        }
    } else {
        match gfx_audio_alsa_open(device, rate, latency_ms) {
            Result::Ok(a) => {
                Result::Ok(GfxAudioOut {
                        kind: 0,
                        open: a.pcm != 0,
                        rate: a.rate,
                        alsa: a,
                        win: winmm_dummy(),
                    })
            }
            Result::Err(e) => Result::Err(e),
        }
    }
}

fn gfx_audio_write(h: GfxAudioOut, samples: Array<Int>) -> Result<Int, String> {
    if h.kind == 1 {
        winmm_write(h.win, samples)
    } else {
        gfx_audio_alsa_write(h.alsa, samples)
    }
}

fn gfx_audio_drain(h: GfxAudioOut) -> Result<Unit, String> {
    if h.kind == 1 {
        winmm_drain(h.win)
    } else {
        gfx_audio_alsa_drain(h.alsa)
    }
}

fn gfx_audio_close(h: GfxAudioOut) -> Unit {
    if h.kind == 1 {
        winmm_close(h.win)
    } else {
        gfx_audio_alsa_close(h.alsa)
    }
}
