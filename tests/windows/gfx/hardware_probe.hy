// Windows W5 interactive hardware probe (non-golden; run on the real host to
// record what Session 0 / the desktop supports):
//   * CreateWindowExW + ShowWindow + DIB present + GetAsyncKeyState/GetCursorPos
//     polling (window is hidden over SSH; the call succeeds in Session 0);
//   * WinMM waveOut default device open/write/drain/close (reports a clean
//     error when no audio device is available);
//   * WinMM null sink ("null") and an unknown device name.
// Exit code is 0 even when a device is unavailable (graceful error lines).
import "../../../stdlib/gfx/gfx.hy"
import "../../../stdlib/gfx/backend.hy"

fn main() -> Int {
    println("platform: windows={}", gfx_backend_is_windows())
    match gfx_window_open("hydrogen hardware probe", 160, 100) {
        Result::Ok(win) => {
            println("window: ok")
            var cmds: Array<GfxCmd> = []
            cmds.push(gfx_fill_rect(10, 10, 50, 20, GFX_RED))
            cmds.push(gfx_text(10, 40, "probe", GFX_WHITE, 2))
            var imgs: Array<Image> = []
            gfx_window_present(win, 0xFF101418, cmds, imgs)
            let evs = gfx_window_poll(win)
            println("window: presented poll_events={} client={}x{}", evs.len(), win.win32.width,
                win.win32.height)
            gfx_window_set_title(win, "hydrogen hardware probe (renamed)")
            gfx_window_close(win)
        }
        Result::Err(e) => {
            println("window: err={}", e)
        }
    }
    println("waveout: num_devs={}", winmm_num_devs())
    var samples: Array<Int> = []
    var i = 0
    while i < 4410 * 2 {
        samples.push( (i * 37) % 2000 - 1000)
        i += 1
    }
    match gfx_audio_open("default", 44100, 80) {
        Result::Ok(a) => {
            println("audio_default: open kind={} rate={}", a.kind, a.rate)
            match gfx_audio_write(a, samples) {
                Result::Ok(n) => println("audio_default: wrote={}", n),
                Result::Err(e) => println("audio_default: write_err={}", e),
            }
            match gfx_audio_drain(a) {
                Result::Ok(_) => println("audio_default: drain_ok=true"),
                Result::Err(e) => println("audio_default: drain_err={}", e),
            }
            gfx_audio_close(a)
        }
        Result::Err(e) => {
            println("audio_default: err={}", e)
        }
    }
    match gfx_audio_open("null", 44100, 80) {
        Result::Ok(a) => {
            match gfx_audio_write(a, samples) {
                Result::Ok(n) => println("audio_null: wrote={}", n),
                Result::Err(e) => println("audio_null: write_err={}", e),
            }
            match gfx_audio_drain(a) {
                Result::Ok(_) => println("audio_null: drain_ok=true"),
                Result::Err(e) => println("audio_null: drain_err={}", e),
            }
            gfx_audio_close(a)
        }
        Result::Err(e) => {
            println("audio_null: err={}", e)
        }
    }
    match gfx_audio_open("hydrogen_no_such_device", 44100, 80) {
        Result::Ok(a) => {
            gfx_audio_close(a)
            println("audio_bad: unexpectedly ok")
        }
        Result::Err(e) => {
            println("audio_bad: err={}", e)
        }
    }
    println("probe: exit=0")
    0
}
