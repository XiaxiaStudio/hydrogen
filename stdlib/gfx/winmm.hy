// Windows WaveOut (winmm) audio backend for the Hydrogen gfx audio engine.
//
// Built on the pure-H Win32 FFI (win32_ffi.windows.hy, winmm_min prototypes in
// win32_min.h) and the same pure-H mixer as every other target.  Output format
// is fixed: stereo, signed 16-bit little-endian, 44.1 kHz by default.
//
// Devices:
//   "default"        WAVE_MAPPER (system default waveOut device)
//   "null"           built-in null sink: accepts frames and returns their
//                    count without opening any device (headless/CI tests; no
//                    WinMM call, so `--audio --audio-device null` works over
//                    SSH in Session 0 and matches the ALSA "null" summary)
//   "<number>"       numeric waveOut device id
//   anything else    clear Err (never panics)
//
// Playback is asynchronous: each write allocates a WAVEHDR + S16_LE buffer,
// prepares it, calls waveOutWrite and queues it in an 8-slot ring stored in a
// small C state block (shared by WinAudioOut copies).  When the ring is full
// the oldest header is waited on (WHDR_DONE) and unprepared/freed.  drain()
// waits for every queued buffer; close() resets the device and frees the ring.
//
// Platform-gated: on Linux targets every winmm extern is a zero-returning H
// stub, so this module compiles there; the portable backend (backend.hy)
// selects ALSA via win32_available() and never calls these functions.
import "audio.hy"
import "win32.hy"

const WINMM_RING_SLOTS: Int = 8
const WINMM_STATE_BYTES: Int = 128
const WINMM_STATE_COUNT: Int = 64
const WINMM_STATE_HEAD: Int = 72
const WINMM_STATE_TAIL: Int = 80
const WINMM_WAVE_MAPPER: Int = 0xFFFFFFFF
const WINMM_WHDR_DONE: Int = 1
const WINMM_WAVEHDR_BYTES: Int = 48
const WINMM_WAVERR_STILLPLAYING: Int = 33

// Native handle.  Copies share the same device/state; close once.
struct WinAudioOut {
    hwo: Int, // HWAVEOUT (0 for a null sink or a closed handle)
    rate: Int,
    null_sink: Bool,
    state: Int, // C ring state (0 for a null sink)
}

fn winmm_dummy() -> WinAudioOut {
    WinAudioOut { hwo: 0, rate: 0, null_sink: false, state: 0 }
}

fn winmm_nothing() -> Unit {
}

fn winmm_error_text(rc: Int) -> String {
    if rc == 0 {
        return "no error"
    }
    if rc == 2 {
        return "bad device id"
    }
    if rc == 4 {
        return "all waveOut devices are in use"
    }
    if rc == 5 {
        return "invalid handle"
    }
    if rc == 6 {
        return "no audio driver"
    }
    if rc == 7 {
        return "out of memory"
    }
    if rc == 32 {
        return "unsupported waveform format"
    }
    if rc == 33 {
        return "buffer still playing"
    }
    "code " + str(rc)
}

// Number of waveOut devices reported by WinMM (diagnostics/probe).
fn winmm_num_devs() -> Int {
    waveOutGetNumDevs()
}

// Open `device` for stereo S16_LE playback at `rate` Hz.
fn winmm_open(device: String, rate: Int) -> Result<WinAudioOut, String> {
    if !gfx_audio_rate_valid(rate) {
        return Result::Err("winmm: sample rate must be 8000..192000 (got " + str(rate) + ")")
    }
    if device == "null" {
        return Result::Ok(WinAudioOut { hwo: 0, rate: rate, null_sink: true, state: 0 })
    }
    var dev_id = WINMM_WAVE_MAPPER
    if device != "default" && device != "" {
        match device.parse_int() {
            Option::Some(v) => {
                if v < 0 || v > 0x7FFFFFFF {
                    return Result::Err("winmm: device id out of range: '" + device + "'")
                }
                dev_id = v
            }
            Option::None => {
                return Result::Err("winmm: unknown waveOut device '" + device +
                    "' (use 'default', 'null', or a numeric device id)")
            }
        }
    }
    let state = win32_alloc_zero(WINMM_STATE_BYTES)
    let fmt = win32_alloc_zero(24)
    let slot = win32_alloc_zero(8)
    if state == 0 || fmt == 0 || slot == 0 {
        if state != 0 {
            free(state)
        }
        if fmt != 0 {
            free(fmt)
        }
        if slot != 0 {
            free(slot)
        }
        return Result::Err("winmm: out of memory")
    }
    // WAVEFORMATEX (18 bytes, zero-padded to 24):
    //   0 wFormatTag(2)=1 (PCM) | nChannels(2)=2 | nSamplesPerSec(4)=rate
    //   8 nAvgBytesPerSec(4)=rate*4 | nBlockAlign(2)=4 | wBitsPerSample(2)=16
    //  16 cbSize(2)=0
    win32_w64(fmt, 0, 1 | (2 << 16) | (rate << 32))
    win32_w64(fmt, 8, (rate * 4) | (4 << 32) | (16 << 48))
    let rc = waveOutOpen(slot, dev_id, fmt, 0, 0, 0)
    let hwo = win32_r64(slot, 0)
    free(fmt)
    free(slot)
    if rc != 0 || hwo == 0 {
        free(state)
        return Result::Err("winmm: cannot open waveOut device '" + device + "' (" +
            winmm_error_text(rc) + ")")
    }
    Result::Ok(WinAudioOut { hwo: hwo, rate: rate, null_sink: false, state: state })
}

fn winmm_ring_count(state: Int) -> Int {
    win32_r64(state, WINMM_STATE_COUNT)
}

fn winmm_ring_set_count(state: Int, count: Int) -> Unit {
    win32_w64(state, WINMM_STATE_COUNT, count)
}

fn winmm_ring_slot(state: Int, i: Int) -> Int {
    win32_r64(state, i * 8)
}

fn winmm_ring_set_slot(state: Int, i: Int, v: Int) -> Unit {
    win32_w64(state, i * 8, v)
}

// Wait for the oldest queued WAVEHDR to finish, unprepare it and free the
// header + sample buffer.  Returns true on success (or when the ring is
// empty), false when playback had to be reset because it did not finish.
fn winmm_reap(hwo: Int, state: Int) -> Bool {
    let count = winmm_ring_count(state)
    if count <= 0 {
        return true
    }
    let head = win32_r64(state, WINMM_STATE_HEAD)
    let hdr = winmm_ring_slot(state, head)
    var ok = true
    if hdr != 0 {
        var spins = 0
        var done = false
        loop {
            let flags = win32_r64(hdr, 24) & 0xFFFFFFFF
            if (flags & WINMM_WHDR_DONE) != 0 {
                done = true
                break
            }
            if spins > 10000 {
                break
            }
            sleep_ms(1)
            spins += 1
        }
        if !done {
            ok = false
            let rr = waveOutReset(hwo)
            var k = 0
            while k < 2000 {
                let flags = win32_r64(hdr, 24) & 0xFFFFFFFF
                if (flags & WINMM_WHDR_DONE) != 0 {
                    break
                }
                sleep_ms(1)
                k += 1
            }
        }
        let urc = waveOutUnprepareHeader(hwo, hdr, WINMM_WAVEHDR_BYTES)
        let tries = 0
        var u = urc
        var guard = 0
        while u == WINMM_WAVERR_STILLPLAYING && guard < 100 {
            sleep_ms(1)
            u = waveOutUnprepareHeader(hwo, hdr, WINMM_WAVEHDR_BYTES)
            guard += 1
        }
        let data = win32_r64(hdr, 0)
        if data != 0 {
            free(data)
        }
        free(hdr)
        winmm_ring_set_slot(state, head, 0)
    }
    winmm_ring_set_count(state, count - 1)
    win32_w64(state, WINMM_STATE_HEAD, (head + 1) % WINMM_RING_SLOTS)
    ok
}

// Write one block of interleaved stereo S16 samples (samples.len()/2 frames).
// Returns the number of frames queued; the ring is drained asynchronously.
fn winmm_write(handle: WinAudioOut, samples: Array<Int>) -> Result<Int, String> {
    let frames = samples.len() / 2
    if frames <= 0 {
        return Result::Ok(0)
    }
    if handle.null_sink {
        return Result::Ok(frames)
    }
    if handle.hwo == 0 || handle.state == 0 {
        return Result::Err("winmm: write on a closed device")
    }
    let state = handle.state
    if winmm_ring_count(state) >= WINMM_RING_SLOTS {
        let reaped = winmm_reap(handle.hwo, state)
        if !reaped {
            return Result::Err("winmm: playback buffer timed out and was reset")
        }
    }
    let nbytes = frames * 4
    let data = win32_alloc_zero(nbytes)
    if data == 0 {
        return Result::Err("winmm: out of memory")
    }
    let nsamp = frames * 2
    var i = 0
    while i < nsamp {
        let v = gfx_audio_sat16(samples[i]) & 0xFFFF
        win32_w8(data, i * 2, v & 0xFF)
        win32_w8(data, i * 2 + 1, (v >> 8) & 0xFF)
        i += 1
    }
    let hdr = win32_alloc_zero(WINMM_WAVEHDR_BYTES)
    if hdr == 0 {
        free(data)
        return Result::Err("winmm: out of memory")
    }
    // WAVEHDR (48 bytes on x64):
    //   0 lpData | 8 dwBufferLength(4)|dwBytesRecorded(4) | 16 dwUser
    //  24 dwFlags(4)|dwLoops(4) | 32 lpNext | 40 reserved
    win32_w64(hdr, 0, data)
    win32_w64(hdr, 8, nbytes)
    let prc = waveOutPrepareHeader(handle.hwo, hdr, WINMM_WAVEHDR_BYTES)
    if prc != 0 {
        free(hdr)
        free(data)
        return Result::Err("winmm: waveOutPrepareHeader failed (" + winmm_error_text(prc) + ")")
    }
    let wrc = waveOutWrite(handle.hwo, hdr, WINMM_WAVEHDR_BYTES)
    if wrc != 0 {
        let urc = waveOutUnprepareHeader(handle.hwo, hdr, WINMM_WAVEHDR_BYTES)
        free(hdr)
        free(data)
        return Result::Err("winmm: waveOutWrite failed (" + winmm_error_text(wrc) + ")")
    }
    let tail = win32_r64(state, WINMM_STATE_TAIL)
    winmm_ring_set_slot(state, tail, hdr)
    winmm_ring_set_count(state, winmm_ring_count(state) + 1)
    win32_w64(state, WINMM_STATE_TAIL, (tail + 1) % WINMM_RING_SLOTS)
    Result::Ok(frames)
}

// Wait until every queued buffer has finished playing.  Safe on a null sink
// or closed handle (returns Ok).
fn winmm_drain(handle: WinAudioOut) -> Result<Unit, String> {
    if handle.null_sink || handle.hwo == 0 || handle.state == 0 {
        return Result::Ok(winmm_nothing())
    }
    var all_ok = true
    while winmm_ring_count(handle.state) > 0 {
        if !winmm_reap(handle.hwo, handle.state) {
            all_ok = false
        }
    }
    if !all_ok {
        return Result::Err("winmm: playback buffer timed out and was reset")
    }
    Result::Ok(winmm_nothing())
}

// Stop playback, release all queued buffers and close the device.  Idempotent
// on a zeroed handle; call once per open.
fn winmm_close(handle: WinAudioOut) -> Unit {
    if handle.hwo != 0 {
        let rr = waveOutReset(handle.hwo)
        if handle.state != 0 {
            while winmm_ring_count(handle.state) > 0 {
                let ok = winmm_reap(handle.hwo, handle.state)
            }
        }
        let crc = waveOutClose(handle.hwo)
    }
    if handle.state != 0 {
        free(handle.state)
    }
}
