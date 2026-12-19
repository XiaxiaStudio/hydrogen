// Optional ALSA PCM output backend for the Hydrogen gfx audio engine.
//
// Built on extern "C" FFI against libasound.so.2 (no ALSA headers needed; see
// alsa_min.h).  Build/run any program importing this module with:
//
//   ./build/hydrogen run <prog.hy> \
//       --include stdlib/gfx/alsa_min.h --link asound -- <args>
//   ./build/hydrogen build <prog.hy> -o prog \
//       --include stdlib/gfx/alsa_min.h --link asound
//
// (`--link asound` resolves libasound.so.2 from the standard library
// directories, e.g. /lib/aarch64-linux-gnu/libasound.so.2; an explicit path
// `--link /path/to/libasound.so.2` also works.)
//
// Output format is fixed: stereo, signed 16-bit little-endian, interleaved
// (S16_LE / RW_INTERLEAVED, 2 channels), 44100 Hz by default, with ALSA soft
// resampling enabled.  Without a usable audio device, gfx_audio_alsa_open()
// returns a clear Result::Err (e.g. "alsa: cannot open PCM device 'default':
// ...") and never panics; callers can stay silent or report the error.
//
// Writing samples allocates a temporary C buffer (malloc/free) and fills it
// byte-by-byte from the mixer's Int samples with memset (Int-only FFI calls),
// then passes the buffer address to snd_pcm_writei; no H heap allocations are
// made per write, which keeps the bump allocator quiet in the audio loop.
//
// The "null" ALSA device (device name "null") accepts the full open / set
// params / writei / drain / close path without hardware — useful for tests
// and headless checks on machines with libasound but no sound card.
//
// LIMITATIONS (see docs/GAME_DEV.md):
//   * Raw pointers are read/written through libc malloc/memmove (cptr.hy) for
//     snd_pcm_open's output handle; assumes little-endian 64-bit Linux.
//   * Blocking playback only (no non-blocking mode, no poll callbacks, no
//     device enumeration, no latency tuning beyond snd_pcm_set_params).
//   * No volume control (mixer volume is applied before the PCM write).
//   * Windows WinMM output is a 1.x item (not implemented here).
import "audio.hy"
import "cptr.hy"

// --- ALSA (prototypes in alsa_min.h) ---------------------------------------
extern "C" fn snd_pcm_open(ppcm: Int, name: String, stream: Int, mode: Int) -> Int;
extern "C" fn snd_pcm_set_params(
    pcm: Int, format: Int, access: Int, channels: Int, rate: Int, soft_resample: Int, latency: Int,
) -> Int;
extern "C" fn snd_pcm_writei(pcm: Int, buffer: Int, size: Int) -> Int;
extern "C" fn snd_pcm_recover(pcm: Int, err: Int, silent: Int) -> Int;
extern "C" fn snd_pcm_drain(pcm: Int) -> Int;
extern "C" fn snd_pcm_close(pcm: Int) -> Int;
extern "C" fn snd_strerror(errnum: Int) -> String;

// ALSA enums (asoundlib.h / pcm.h): SND_PCM_STREAM_PLAYBACK = 0,
// SND_PCM_FORMAT_S16_LE = 2, SND_PCM_ACCESS_RW_INTERLEAVED = 3.
const ALSA_STREAM_PLAYBACK: Int = 0
const ALSA_FORMAT_S16_LE: Int = 2
const ALSA_ACCESS_RW_INTERLEAVED: Int = 3
const ALSA_CHANNELS: Int = 2
const ALSA_DEFAULT_DEVICE: String = "default"
const ALSA_DEFAULT_RATE: Int = 44100
const ALSA_DEFAULT_LATENCY_MS: Int = 80

// Open PCM output handle.  `pcm` is the snd_pcm_t* handle (Int), `rate` the
// negotiated output sample rate.  Copies of AlsaOut refer to the same handle;
// close it once with gfx_audio_alsa_close.
struct AlsaOut {
    pcm: Int,
    rate: Int,
}

fn alsa_nothing() -> Unit {
}

// Read one byte at p + off through a scratch window (memmove returns the
// destination bytes up to the first NUL; a NUL byte yields "" -> 0).
fn alsa_read_byte(scratch: Int, p: Int, off: Int) -> Int {
    let s = memmove(scratch, p + off, 1)
    if s.len() == 0 {
        return 0
    }
    gfx_byte_value(s)
}

// Human-readable ALSA error text for a return code (snd_strerror).
fn gfx_audio_alsa_strerror(rc: Int) -> String {
    snd_strerror(rc)
}

// Open `device` (usually "default"; "null" works without hardware) for stereo
// S16_LE playback at `rate` Hz with a target latency of `latency_ms`.
// Returns a clear Err when the device cannot be opened or configured.
fn gfx_audio_alsa_open(
    device: String, rate: Int, latency_ms: Int,
) -> Result<AlsaOut, String> {
    if !gfx_audio_rate_valid(rate) {
        return Result::Err("alsa: sample rate must be 8000..192000 (got " + str(rate) + ")")
    }
    var lat = latency_ms
    if lat < 10 {
        lat = 10
    }
    if lat > 5000 {
        lat = 5000
    }
    let buf = malloc(16)
    if buf == 0 {
        return Result::Err("alsa: out of memory")
    }
    let z = memset(buf, 0, 16)
    let rc = snd_pcm_open(buf, device, ALSA_STREAM_PLAYBACK, 0)
    if rc < 0 {
        let msg = snd_strerror(rc)
        free(buf)
        return Result::Err("alsa: cannot open PCM device '" + device + "': " + msg +
            " (code " + str(rc) + "; is an audio device available?)")
    }
    // Little-endian 64-bit pointer at buf[0..8).
    var pcm = 0
    var i = 0
    while i < 8 {
        let b = alsa_read_byte(buf + 8, buf, i)
        pcm = pcm | (b << (i * 8))
        i += 1
    }
    free(buf)
    if pcm == 0 {
        return Result::Err("alsa: open returned a null PCM handle")
    }
    let prc = snd_pcm_set_params(pcm, ALSA_FORMAT_S16_LE, ALSA_ACCESS_RW_INTERLEAVED,
        ALSA_CHANNELS, rate, 1, lat * 1000)
    if prc < 0 {
        let msg = snd_strerror(prc)
        let close_rc = snd_pcm_close(pcm)
        return Result::Err("alsa: cannot configure PCM device '" + device + "': " + msg +
            " (code " + str(prc) + ")")
    }
    Result::Ok(AlsaOut { pcm: pcm, rate: rate })
}

// Open the default device at 44100 Hz with the default latency.
fn gfx_audio_alsa_open_default() -> Result<AlsaOut, String> {
    gfx_audio_alsa_open(ALSA_DEFAULT_DEVICE, ALSA_DEFAULT_RATE, ALSA_DEFAULT_LATENCY_MS)
}

// Internal: write `frames` stereo frames (4 bytes per frame) from
// the C buffer at address `buf` to the PCM device.  Partial writes continue
// from the current offset; underruns/errors go through snd_pcm_recover and
// retry (bounded).  Returns the number of frames written.
fn alsa_write_raw(handle: AlsaOut, buf: Int, frames: Int) -> Result<Int, String> {
    var done = 0
    var retries = 0
    while done < frames {
        let remaining = frames - done
        let rc = snd_pcm_writei(handle.pcm, buf + done * 4, remaining)
        if rc < 0 {
            let r2 = snd_pcm_recover(handle.pcm, rc, 1)
            if r2 < 0 {
                return Result::Err("alsa: write failed: " + snd_strerror(rc) + " (recover: " +
                    snd_strerror(r2) + ", code " + str(r2) + ")")
            }
            retries += 1
            if retries > 32 {
                return Result::Err("alsa: write kept failing after recover (code " + str(rc) + ")")
            }
        } else if rc == 0 {
            retries += 1
            if retries > 32 {
                return Result::Err("alsa: write made no progress")
            }
        } else {
            done += rc
            retries = 0
        }
    }
    Result::Ok(done)
}

// Write raw interleaved S16_LE stereo bytes (`frames` frames = 4 * frames
// bytes; at most bytes.len() / 4 frames are written).  The byte string is
// copied into a temporary C buffer so embedded NULs are preserved.
fn gfx_audio_alsa_write_bytes(
    handle: AlsaOut, bytes: String, frames: Int,
) -> Result<Int, String> {
    if frames <= 0 {
        return Result::Ok(0)
    }
    if handle.pcm == 0 {
        return Result::Err("alsa: write on a closed PCM handle")
    }
    var nframes = frames
    if bytes.len() < nframes * 4 {
        nframes = bytes.len() / 4
    }
    if nframes <= 0 {
        return Result::Ok(0)
    }
    let nbytes = nframes * 4
    let buf = malloc(nbytes)
    if buf == 0 {
        return Result::Err("alsa: out of memory")
    }
    let cp = memcpy(buf, bytes, nbytes)
    let res = alsa_write_raw(handle, buf, nframes)
    free(buf)
    res
}

// Convert `samples` (interleaved stereo PCM16 Ints, as produced by
// AudioMixer::render) into S16_LE bytes inside a temporary C buffer and write
// them to the device.  No H heap allocation is made for the byte conversion.
fn gfx_audio_alsa_write(handle: AlsaOut, samples: Array<Int>) -> Result<Int, String> {
    let frames = samples.len() / 2
    if frames <= 0 {
        return Result::Ok(0)
    }
    if handle.pcm == 0 {
        return Result::Err("alsa: write on a closed PCM handle")
    }
    let nbytes = frames * 4
    let buf = malloc(nbytes)
    if buf == 0 {
        return Result::Err("alsa: out of memory")
    }
    let nsamp = frames * 2
    var i = 0
    while i < nsamp {
        let v = gfx_audio_sat16(samples[i]) & 0xFFFF
        // memset with Int arguments only: unlike String FFI arguments it does
        // not copy the string to a fresh NUL-terminated buffer, so filling the
        // C buffer allocates nothing on the H bump heap.
        let r1 = memset(buf + i * 2, v & 0xFF, 1)
        let r2 = memset(buf + i * 2 + 1, (v >> 8) & 0xFF, 1)
        i += 1
    }
    let res = alsa_write_raw(handle, buf, frames)
    free(buf)
    res
}

// Wait for all queued frames to finish playing (drain).  Safe on a closed
// handle (returns Ok).
fn gfx_audio_alsa_drain(handle: AlsaOut) -> Result<Unit, String> {
    if handle.pcm == 0 {
        return Result::Ok(alsa_nothing())
    }
    let rc = snd_pcm_drain(handle.pcm)
    if rc < 0 {
        let r2 = snd_pcm_recover(handle.pcm, rc, 1)
        if r2 < 0 {
            return Result::Err("alsa: drain failed: " + snd_strerror(rc) + " (code " + str(rc) + ")")
        }
    }
    Result::Ok(alsa_nothing())
}

// Close the PCM handle (idempotent for pcm == 0).
fn gfx_audio_alsa_close(handle: AlsaOut) -> Unit {
    if handle.pcm != 0 {
        let rc = snd_pcm_close(handle.pcm)
    }
}
