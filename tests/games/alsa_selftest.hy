// ALSA backend self-test (stdlib/gfx/alsa.hy).
// Build/run with:
//   ./build/hydrogen run tests/games/alsa_selftest.hy \
//       --include stdlib/gfx/alsa_min.h --link asound -- null
// The first argument is the ALSA PCM device (default "null"); "null" is
// ALSA's built-in null plugin and exercises open/set_params/writei/drain/close
// without sound hardware.  Invalid devices/rates must return clear Err values
// (never panic); the exit code is 0 either way so tests can inspect the lines.
import "../../stdlib/gfx/gfx.hy"
import "../../stdlib/gfx/alsa.hy"

fn main() -> Int {
    let argv = args()
    let dev = if argv.len() > 1 { argv[1] } else { "null" }
    match gfx_audio_alsa_open(dev, 44100, 40) {
        Result::Ok(h) => {
            var clips: Array<AudioClip> = []
            clips.push(gfx_audio_tone(440, 50, 80, 4))
            var m = AudioMixer::new()
            m = m.register(gfx_audio_voice_new(0, 80, 0, false))
            let out = m.render(clips, 441)
            let pcm_hash = gfx_audio_hash_samples(out.samples)
            var wrote = -1
            var werr = ""
            match gfx_audio_alsa_write(h, out.samples) {
                Result::Ok(n) => {
                    wrote = n
                }
                Result::Err(e) => {
                    werr = e
                }
            }
            let drain_ok = gfx_audio_alsa_drain(h).is_ok()
            gfx_audio_alsa_close(h)
            println("open: ok rate={} frames={} wrote={} hash={} drain_ok={} write_err={}",
                h.rate, out.samples.len() / 2, wrote, gfx_hex64(pcm_hash), drain_ok, werr)
        }
        Result::Err(e) => {
            println("open: err={}", e)
        }
    }
    // Invalid device: clean error, no panic.
    match gfx_audio_alsa_open("hydrogen_no_such_device", 44100, 40) {
        Result::Ok(h) => {
            gfx_audio_alsa_close(h)
            println("bad_device: unexpectedly opened")
        }
        Result::Err(e) => {
            println("bad_device: err={}", e)
        }
    }
    // Invalid rate: rejected before touching ALSA.
    match gfx_audio_alsa_open("null", 100, 40) {
        Result::Ok(h) => {
            gfx_audio_alsa_close(h)
            println("bad_rate: unexpectedly opened")
        }
        Result::Err(e) => {
            println("bad_rate: err={}", e)
        }
    }
    // Closed-handle operations: clean error / no-op, never a crash.
    let closed = AlsaOut { pcm: 0, rate: 0 }
    match gfx_audio_alsa_write(closed, [1, 2, 3, 4]) {
        Result::Ok(_) => {
            println("closed_write: unexpectedly ok")
        }
        Result::Err(e) => {
            println("closed_write: err={}", e)
        }
    }
    let drain_ok2 = gfx_audio_alsa_drain(closed).is_ok()
    gfx_audio_alsa_close(closed)
    println("closed: drain_ok={} close_ok=true", drain_ok2)
    0
}
