// Pure-H PCM audio mixing engine for the Hydrogen gfx library.
//
// Everything here is deterministic, integer-only H: no FFI, no floating point,
// no device I/O.  The optional ALSA backend lives in alsa.hy (import separately
// and build with --include stdlib/gfx/alsa_min.h --link asound).
//
// Pipeline
//   AudioClip     PCM16 samples + source sample rate (from WAV via
//                 gfx_wav_decode, or generated: tone / beep / noise / notes)
//   AudioVoice    playback of a clip: start position (Q16.16), volume 0..100,
//                 pan -100..100, looping, fade in/out (output frames), playback
//                 rate 25..400 % (nearest-neighbour pitch/speed change)
//   AudioMixer    output sample rate + playback voices; `render(clips, frames)`
//                 mixes `frames` stereo frames into interleaved signed 16-bit
//                 samples (Array<Int>, L,R,L,R,...), saturating to [-32768, 32767].
//                 Clips are kept in a separate array passed read-only to render.
//   AudioSoftSink recorder for tests/headless runs: accumulates rendered
//                 samples and a streaming FNV-1a hash.
//
// Value semantics and allocation notes (bump allocator, nothing is freed):
//   * `clips` is passed to render() read-only, so the native backend passes it
//     by reference without cloning the PCM arrays.  Keep the clip array in a
//     local variable and pass it to `mixer.render(clips, frames)`; do NOT copy
//     AudioClip values in the audio loop (each copy deep-clones the samples).
//   * `render` returns a fresh AudioRender; its sample array is copied once
//     when placed in the result struct (O(frames), linear in the chunk).
//   * Mixing is linear in frames * active voices; there is no hardware mixing
//     and no resampling filter beyond nearest-neighbour (rate conversion is
//     exact Q16.16 stepping; no anti-aliasing).
//
// Stereo / mono: mono clips feed both output channels.  Pan is a linear
// balance law: pan=-100 -> left only, pan=0 -> both at full gain, pan=+100 ->
// right only.  Fade-in/fade-out are linear ramps over output frames; fade-out
// applies to the tail of non-looping voices (looping voices ignore fade_out,
// fade_in runs once when the voice starts); with fade_out = N the last N
// output frames ramp linearly down to 0 (the final frame is silent).
import "bytes.hy"
import "wav.hy"

const AUDIO_DEFAULT_RATE: Int = 44100
const AUDIO_MIN_RATE: Int = 8000
const AUDIO_MAX_RATE: Int = 192000
const AUDIO_MIN_I16: Int = -32768
const AUDIO_MAX_I16: Int = 32767
const AUDIO_Q15: Int = 32768
const AUDIO_ONE_FRAME: Int = 65536

// 256-entry sine table in Q15 (32767 = +1.0), one full cycle starting at 0.
const AUDIO_SIN: Array<Int> = [
    0, 804, 1608, 2410, 3212, 4011, 4808, 5602,
    6393, 7179, 7962, 8739, 9512, 10278, 11039, 11793,
    12539, 13279, 14010, 14732, 15446, 16151, 16846, 17530,
    18204, 18868, 19519, 20159, 20787, 21403, 22005, 22594,
    23170, 23731, 24279, 24811, 25329, 25832, 26319, 26790,
    27245, 27683, 28105, 28510, 28898, 29268, 29621, 29956,
    30273, 30571, 30852, 31113, 31356, 31580, 31785, 31971,
    32137, 32285, 32412, 32521, 32609, 32678, 32728, 32757,
    32767, 32757, 32728, 32678, 32609, 32521, 32412, 32285,
    32137, 31971, 31785, 31580, 31356, 31113, 30852, 30571,
    30273, 29956, 29621, 29268, 28898, 28510, 28105, 27683,
    27245, 26790, 26319, 25832, 25329, 24811, 24279, 23731,
    23170, 22594, 22005, 21403, 20787, 20159, 19519, 18868,
    18204, 17530, 16846, 16151, 15446, 14732, 14010, 13279,
    12539, 11793, 11039, 10278, 9512, 8739, 7962, 7179,
    6393, 5602, 4808, 4011, 3212, 2410, 1608, 804,
    0,-804,-1608,-2410,-3212,-4011,-4808,-5602,
    -6393,-7179,-7962,-8739,-9512,-10278,-11039,-11793,
    -12539,-13279,-14010,-14732,-15446,-16151,-16846,-17530,
    -18204,-18868,-19519,-20159,-20787,-21403,-22005,-22594,
    -23170,-23731,-24279,-24811,-25329,-25832,-26319,-26790,
    -27245,-27683,-28105,-28510,-28898,-29268,-29621,-29956,
    -30273,-30571,-30852,-31113,-31356,-31580,-31785,-31971,
    -32137,-32285,-32412,-32521,-32609,-32678,-32728,-32757,
    -32767,-32757,-32728,-32678,-32609,-32521,-32412,-32285,
    -32137,-31971,-31785,-31580,-31356,-31113,-30852,-30571,
    -30273,-29956,-29621,-29268,-28898,-28510,-28105,-27683,
    -27245,-26790,-26319,-25832,-25329,-24811,-24279,-23731,
    -23170,-22594,-22005,-21403,-20787,-20159,-19519,-18868,
    -18204,-17530,-16846,-16151,-15446,-14732,-14010,-13279,
    -12539,-11793,-11039,-10278,-9512,-8739,-7962,-7179,
    -6393,-5602,-4808,-4011,-3212,-2410,-1608,-804,
]

// --- Small numeric helpers ---------------------------------------------------

fn gfx_audio_rate_valid(rate: Int) -> Bool {
    rate >= AUDIO_MIN_RATE && rate <= AUDIO_MAX_RATE
}

// Saturate an Int to the signed 16-bit PCM range.
fn gfx_audio_sat16(s: Int) -> Int {
    if s > AUDIO_MAX_I16 {
        return AUDIO_MAX_I16
    }
    if s < AUDIO_MIN_I16 {
        return AUDIO_MIN_I16
    }
    s
}

fn gfx_audio_clamp_volume(volume: Int) -> Int {
    if volume < 0 {
        return 0
    }
    if volume > 100 {
        return 100
    }
    volume
}

fn gfx_audio_clamp_pan(pan: Int) -> Int {
    if pan < -100 {
        return -100
    }
    if pan > 100 {
        return 100
    }
    pan
}

// Linear fade envelope in Q15 (0..32768) for source frame `i` of `frames`
// with fade ramps of `fade_frames` at both ends (clamped to half the clip).
fn gfx_audio_env(i: Int, frames: Int, fade_frames: Int) -> Int {
    if fade_frames <= 0 || frames <= 0 {
        return AUDIO_Q15
    }
    var f = fade_frames
    if f > frames / 2 {
        f = frames / 2
    }
    if f <= 0 {
        return AUDIO_Q15
    }
    if i < f {
        return i * AUDIO_Q15 / f
    }
    if i >= frames - f {
        return (frames - 1 - i) * AUDIO_Q15 / f
    }
    AUDIO_Q15
}

// --- AudioClip ---------------------------------------------------------------

// Immutable PCM16 clip.  `samples` holds signed 16-bit values interleaved by
// channel (mono: frames entries, stereo: 2 * frames entries).
struct AudioClip {
    rate: Int,
    channels: Int,
    frames: Int,
    samples: Array<Int>,
}

// Convert a decoded WAV (mono or stereo PCM16) into an AudioClip.  The sample
// array is copied once (value semantics).
fn gfx_audio_clip_from_wav(w: Wav) -> AudioClip {
    if w.channels != 1 && w.channels != 2 {
        panic("gfx_audio_clip_from_wav: mono or stereo WAV required")
    }
    if !gfx_audio_rate_valid(w.sample_rate) {
        panic("gfx_audio_clip_from_wav: sample rate must be 8000..192000")
    }
    if w.samples.len() % w.channels != 0 {
        panic("gfx_audio_clip_from_wav: sample count is not a multiple of channels")
    }
    let frames = w.samples.len() / w.channels
    AudioClip { rate: w.sample_rate, channels: w.channels, frames: frames, samples: w.samples }
}

// Load and decode a PCM16 WAV file as an AudioClip.
fn gfx_audio_load_wav(path: String) -> Result<AudioClip, String> {
    match read_file(path) {
        Result::Ok(data) => match gfx_wav_decode(data) {
            Result::Ok(w) => Result::Ok(gfx_audio_clip_from_wav(w)),
            Result::Err(e) => Result::Err(path + ": " + e),
        },
        Result::Err(e) => Result::Err("cannot read wav '" + path + "': " + e),
    }
}

// Deterministic FNV-1a hash over a clip's header + PCM samples (63-bit).
fn gfx_audio_clip_hash(clip: AudioClip) -> Int {
    var v = 1469598103934665603
    v = (v ^ clip.rate) * 1099511628211
    v = (v ^ clip.channels) * 1099511628211
    v = (v ^ clip.frames) * 1099511628211
    v = gfx_audio_hash_update(v, clip.samples)
    v & 0x7FFFFFFFFFFFFFFF
}

// --- Generated clips ---------------------------------------------------------

// Fixed-rate sine tone (mono), volume 0..100, linear fade in/out of `fade_ms`.
// Frequency 0 generates silence of the requested length.
fn gfx_audio_tone_at(
    rate: Int, freq: Int, ms: Int, volume: Int, fade_ms: Int,
) -> AudioClip {
    if !gfx_audio_rate_valid(rate) {
        panic("gfx_audio_tone_at: sample rate must be 8000..192000")
    }
    if freq < 0 || freq > rate / 2 {
        panic("gfx_audio_tone_at: frequency must be 0..rate/2")
    }
    var frames = 0
    if ms > 0 {
        frames = rate * ms / 1000
    }
    let vol = gfx_audio_clamp_volume(volume)
    var fade_frames = 0
    if fade_ms > 0 {
        fade_frames = rate * fade_ms / 1000
    }
    let inc = freq * 65536 / rate
    var samples: Array<Int> = []
    var phase = 0
    var i = 0
    while i < frames {
        let base = AUDIO_SIN[ (phase >> 8) & 0xFF]
        let env = gfx_audio_env(i, frames, fade_frames)
        var s = base * vol / 100
        s = (s * env) >> 15
        samples.push(gfx_audio_sat16(s))
        phase = (phase + inc) & 0xFFFF
        i += 1
    }
    AudioClip { rate: rate, channels: 1, frames: frames, samples: samples }
}

// 44.1 kHz mono sine tone.
fn gfx_audio_tone(freq: Int, ms: Int, volume: Int, fade_ms: Int) -> AudioClip {
    gfx_audio_tone_at(AUDIO_DEFAULT_RATE, freq, ms, volume, fade_ms)
}

// Convenience beep: 44.1 kHz, 50% volume, 4 ms fades.
fn gfx_audio_beep(freq: Int, ms: Int) -> AudioClip {
    gfx_audio_tone_at(AUDIO_DEFAULT_RATE, freq, ms, 50, 4)
}

// Fixed-rate deterministic white-ish noise (mono LCG), volume 0..100.
fn gfx_audio_noise_at(
    rate: Int, ms: Int, seed: Int, volume: Int, fade_ms: Int,
) -> AudioClip {
    if !gfx_audio_rate_valid(rate) {
        panic("gfx_audio_noise_at: sample rate must be 8000..192000")
    }
    var frames = 0
    if ms > 0 {
        frames = rate * ms / 1000
    }
    let vol = gfx_audio_clamp_volume(volume)
    var fade_frames = 0
    if fade_ms > 0 {
        fade_frames = rate * fade_ms / 1000
    }
    var state = (seed * 2654435761 + 12345) & 0xFFFFFFFF
    var samples: Array<Int> = []
    var i = 0
    while i < frames {
        state = (state * 1664525 + 1013904223) & 0xFFFFFFFF
        let raw = ( (state >> 9) & 0xFFFF) - AUDIO_Q15
        let env = gfx_audio_env(i, frames, fade_frames)
        var s = raw * vol / 100
        s = (s * env) >> 15
        samples.push(gfx_audio_sat16(s))
        i += 1
    }
    AudioClip { rate: rate, channels: 1, frames: frames, samples: samples }
}

fn gfx_audio_noise(ms: Int, seed: Int, volume: Int, fade_ms: Int) -> AudioClip {
    gfx_audio_noise_at(AUDIO_DEFAULT_RATE, ms, seed, volume, fade_ms)
}

// Sequence of sine notes (mono, each note gets fade_in/fade_out ramps); a
// frequency of 0 is a rest.  Useful for short win/lose jingles.
fn gfx_audio_notes_at(
    rate: Int, notes: Array<Int>, note_ms: Int, volume: Int, fade_ms: Int,
) -> AudioClip {
    if !gfx_audio_rate_valid(rate) {
        panic("gfx_audio_notes_at: sample rate must be 8000..192000")
    }
    let vol = gfx_audio_clamp_volume(volume)
    var note_frames = 0
    if note_ms > 0 {
        note_frames = rate * note_ms / 1000
    }
    var fade_frames = 0
    if fade_ms > 0 {
        fade_frames = rate * fade_ms / 1000
    }
    var samples: Array<Int> = []
    for freq in notes {
        if freq < 0 || freq > rate / 2 {
            panic("gfx_audio_notes_at: frequency must be 0..rate/2")
        }
        let inc = freq * 65536 / rate
        var phase = 0
        var i = 0
        while i < note_frames {
            let base = AUDIO_SIN[ (phase >> 8) & 0xFF]
            let env = gfx_audio_env(i, note_frames, fade_frames)
            var s = base * vol / 100
            s = (s * env) >> 15
            samples.push(gfx_audio_sat16(s))
            phase = (phase + inc) & 0xFFFF
            i += 1
        }
    }
    AudioClip { rate: rate, channels: 1, frames: note_frames * notes.len(), samples: samples }
}

fn gfx_audio_notes(
    notes: Array<Int>, note_ms: Int, volume: Int, fade_ms: Int,
) -> AudioClip {
    gfx_audio_notes_at(AUDIO_DEFAULT_RATE, notes, note_ms, volume, fade_ms)
}

// --- Hashing and PCM byte conversion ----------------------------------------

// Streaming FNV-1a hash over signed 16-bit samples (returns the raw 64-bit
// state; mask with 0x7FFFFFFFFFFFFFFF for display, see gfx_audio_hash_samples).
fn gfx_audio_hash_init() -> Int {
    1469598103934665603
}

fn gfx_audio_hash_update(h: Int, samples: Array<Int>) -> Int {
    var v = h
    for s in samples {
        v = (v ^ (s & 0xFFFF)) * 1099511628211
    }
    v
}

// 63-bit FNV-1a hash of an interleaved sample array.
fn gfx_audio_hash_samples(samples: Array<Int>) -> Int {
    gfx_audio_hash_update(gfx_audio_hash_init(), samples) & 0x7FFFFFFFFFFFFFFF
}

// Interleaved signed 16-bit samples -> little-endian PCM16 byte string
// (2 bytes per sample, suitable for ALSA S16_LE).
fn gfx_audio_pcm16_bytes(samples: Array<Int>) -> String {
    var parts: Array<String> = []
    for s in samples {
        let v = gfx_audio_sat16(s) & 0xFFFF
        parts.push(gfx_byte_char(v & 0xFF))
        parts.push(gfx_byte_char( (v >> 8) & 0xFF))
    }
    gfx_join_strings(parts, 0, parts.len())
}

// --- AudioVoice --------------------------------------------------------------

// One voice playing a clip from `AudioMixer`'s clip array.  `pos` is the
// source frame position in Q16.16; `rate` is the playback rate in percent
// (25..400; 100 = original speed/pitch, 50 = one octave down / double length,
// 200 = one octave up / half length) and also resamples clips whose rate
// differs from the mixer rate (nearest-neighbour).  `played` counts output
// frames rendered so far; `done` is set when the voice finishes (finished
// voices are dropped by render).  Create voices with gfx_audio_voice_new /
// gfx_audio_voice_tuned or `mixer.voice(...)` and tweak fields on a `var`.
struct AudioVoice {
    clip: Int,
    pos: Int,
    rate: Int,
    volume: Int,
    pan: Int,
    looping: Bool,
    fade_in: Int,
    fade_out: Int,
    played: Int,
    done: Bool,
}

// Voice at the start of `clip` with volume 0..100, pan -100..100 and optional
// looping; rate 100, no fades.
fn gfx_audio_voice_new(clip: Int, volume: Int, pan: Int, looping: Bool) -> AudioVoice {
    AudioVoice {
        clip: clip,
        pos: 0,
        rate: 100,
        volume: volume,
        pan: pan,
        looping: looping,
        fade_in: 0,
        fade_out: 0,
        played: 0,
        done: false,
    }
}

// Voice with explicit rate (percent, 25..400) and fade lengths (output frames).
fn gfx_audio_voice_tuned(
    clip: Int, volume: Int, pan: Int, looping: Bool, rate: Int, fade_in: Int, fade_out: Int,
) -> AudioVoice {
    AudioVoice {
        clip: clip,
        pos: 0,
        rate: rate,
        volume: volume,
        pan: pan,
        looping: looping,
        fade_in: fade_in,
        fade_out: fade_out,
        played: 0,
        done: false,
    }
}

// Seek a voice to a source frame (resets the Q16.16 fractional position and
// the `played` counter used by fades; keeps the voice active).
fn gfx_audio_voice_seek(v: AudioVoice, frame: Int) -> AudioVoice {
    var nv = v
    var f = frame
    if f < 0 {
        f = 0
    }
    nv.pos = f * AUDIO_ONE_FRAME
    nv.played = 0
    nv.done = false
    nv
}

// --- AudioMixer --------------------------------------------------------------

// Stereo mixer state: output sample rate + active voice list.  Voices are
// plain values; `register` / `clear_voices` return a new mixer (only the small
// voice list is copied).  `render` advances the voices and returns the new
// mixer together with the rendered interleaved stereo samples.
struct AudioMixer {
    rate: Int,
    voices: Array<AudioVoice>,
}

// Result of AudioMixer::render: interleaved stereo PCM16 samples (L,R,...)
// and the updated mixer (voices advanced, finished voices removed).
struct AudioRender {
    samples: Array<Int>,
    mixer: AudioMixer,
}

impl AudioMixer {
    // Mixer at the default 44100 Hz with no voices.
    fn new() -> AudioMixer {
        AudioMixer { rate: AUDIO_DEFAULT_RATE, voices: [] }
    }

    // Mixer at an explicit output rate (8000..192000 Hz), no voices.
    fn with_rate(rate: Int) -> AudioMixer {
        if !gfx_audio_rate_valid(rate) {
            panic("AudioMixer::with_rate: sample rate must be 8000..192000")
        }
        AudioMixer { rate: rate, voices: [] }
    }

    // New voice bound to clip index `clip` (see gfx_audio_voice_new).
    fn voice(self, clip: Int, volume: Int, pan: Int, looping: Bool) -> AudioVoice {
        gfx_audio_voice_new(clip, volume, pan, looping)
    }

    // Register (push) a voice; returns the updated mixer.
    fn register(self, v: AudioVoice) -> AudioMixer {
        var vs: Array<AudioVoice> = self.voices.slice(0, self.voices.len())
        vs.push(v)
        AudioMixer { rate: self.rate, voices: vs }
    }

    // Stop all voices (clips are not part of the mixer).
    fn clear_voices(self) -> AudioMixer {
        AudioMixer { rate: self.rate, voices: [] }
    }

    // Render `frames` stereo output frames from `voices` using the clips in
    // `clips` (read-only, not copied).  Returns the mixed interleaved samples
    // (2 * frames Ints in -32768..32767) and the updated mixer.
    fn render(self, clips: Array<AudioClip>, frames: Int) -> AudioRender {
        if frames < 0 {
            panic("AudioMixer::render: frames must be >= 0")
        }
        let nv = self.voices.len()
        let nclips = clips.len()
        let rate = self.rate
        // Working copy of the small voice list; updated in place with direct
        // field assignments (copying an AudioVoice value in H allocates, and
        // reading fields directly keeps the audio loop allocation-free).
        var vs: Array<AudioVoice> = self.voices.slice(0, nv)
        // Per-voice constants cached for the whole render call.
        var vclip: Array<Int> = []
        var steps: Array<Int> = []
        var totals: Array<Int> = []
        var gls: Array<Int> = []
        var grs: Array<Int> = []
        var ends: Array<Int> = []
        var i = 0
        while i < nv {
            let ci = vs[i].clip
            if ci < 0 || ci >= nclips {
                panic("AudioMixer::render: voice clip index out of range")
            }
            let c_frames = clips[ci].frames
            let c_rate = clips[ci].rate
            var step = 0
            var total = 0
            var end = 0
            if c_frames > 0 {
                end = c_frames * AUDIO_ONE_FRAME
                var r = vs[i].rate
                if r < 25 {
                    r = 25
                }
                if r > 400 {
                    r = 400
                }
                step = (r * c_rate * AUDIO_ONE_FRAME) / (100 * rate)
                if step < 1 {
                    step = 1
                }
                total = (end + step - 1) / step
            } else {
                vs[i].done = true
            }
            let vol = gfx_audio_clamp_volume(vs[i].volume)
            let pan = gfx_audio_clamp_pan(vs[i].pan)
            let volq = vol * AUDIO_Q15 / 100
            var panl = AUDIO_Q15
            var panr = AUDIO_Q15
            if pan > 0 {
                panl = AUDIO_Q15 - pan * AUDIO_Q15 / 100
            }
            if pan < 0 {
                panr = AUDIO_Q15 + pan * AUDIO_Q15 / 100
            }
            vclip.push(ci)
            steps.push(step)
            totals.push(total)
            gls.push(volq * panl / AUDIO_Q15)
            grs.push(volq * panr / AUDIO_Q15)
            ends.push(end)
            i += 1
        }
        // Preallocated interleaved output (filled_array: one allocation).
        var out: Array<Int> = filled_array(0, frames * 2)
        var f = 0
        while f < frames {
            var la = 0
            var ra = 0
            var vi = 0
            while vi < nv {
                let step = steps[vi]
                let end = ends[vi]
                if !vs[vi].done && step > 0 && end > 0 {
                    if vs[vi].pos >= end {
                        if vs[vi].looping {
                            vs[vi].pos = vs[vi].pos % end
                        } else {
                            vs[vi].done = true
                        }
                    }
                }
                if !vs[vi].done && step > 0 && end > 0 {
                    let ci = vclip[vi]
                    let idx = vs[vi].pos >> 16
                    var sl = 0
                    var sr = 0
                    if clips[ci].channels == 2 {
                        sl = clips[ci].samples[idx * 2]
                        sr = clips[ci].samples[idx * 2 + 1]
                    } else {
                        sl = clips[ci].samples[idx]
                        sr = sl
                    }
                    var env = AUDIO_Q15
                    let fi = vs[vi].fade_in
                    let played = vs[vi].played
                    if fi > 0 && played < fi {
                        env = played * AUDIO_Q15 / fi
                    }
                    let fo = vs[vi].fade_out
                    if !vs[vi].looping && fo > 0 {
                        let total = totals[vi]
                        let start = total - fo
                        if played >= start {
                            // Linear ramp over the last `fo` output frames,
                            // reaching exactly 0 on the final frame.
                            var rem = total - 1 - played
                            if rem < 0 {
                                rem = 0
                            }
                            var eo = rem * AUDIO_Q15 / fo
                            if eo > AUDIO_Q15 {
                                eo = AUDIO_Q15
                            }
                            env = (env * eo) >> 15
                        }
                    }
                    if env > 0 {
                        let gl = (gls[vi] * env) >> 15
                        let gr = (grs[vi] * env) >> 15
                        la += sl * gl
                        ra += sr * gr
                    }
                    vs[vi].pos = vs[vi].pos + step
                    vs[vi].played = played + 1
                    if !vs[vi].looping && vs[vi].pos >= end {
                        vs[vi].done = true
                    }
                }
                vi += 1
            }
            // Q15 accumulator -> PCM16, saturating (no wrap-around).
            out[f * 2] = gfx_audio_sat16(la >> 15)
            out[f * 2 + 1] = gfx_audio_sat16(ra >> 15)
            f += 1
        }
        var kept: Array<AudioVoice> = []
        var k = 0
        while k < nv {
            if !vs[k].done {
                kept.push(vs[k])
            }
            k += 1
        }
        AudioRender {
            samples: out,
            mixer: AudioMixer { rate: rate, voices: kept },
        }
    }
}

// --- AudioSoftSink (test/headless recorder) ----------------------------------

// Records everything an audio device would have played: call write() with the
// same clips and frame counts as the device loop, then inspect samples /
// frames / hash / pcm16().  `write` appends to a flat sample array, so use a
// few large writes (or one write) rather than one write per frame.
struct AudioSoftSink {
    mixer: AudioMixer,
    frames: Int,
    writes: Int,
    samples: Array<Int>,
    hash: Int,
}

impl AudioSoftSink {
    fn new(mixer: AudioMixer) -> AudioSoftSink {
        AudioSoftSink {
            mixer: mixer,
            frames: 0,
            writes: 0,
            samples: [],
            hash: gfx_audio_hash_init(),
        }
    }

    // Render `frames` stereo frames through `clips`, append the samples and
    // advance the mixer; returns the updated sink.
    fn write(self, clips: Array<AudioClip>, frames: Int) -> AudioSoftSink {
        if frames <= 0 {
            return self
        }
        let out = self.mixer.render(clips, frames)
        var all: Array<Int> = self.samples.slice(0, self.samples.len())
        for s in out.samples {
            all.push(s)
        }
        AudioSoftSink {
            mixer: out.mixer,
            frames: self.frames + frames,
            writes: self.writes + 1,
            samples: all,
            hash: gfx_audio_hash_update(self.hash, out.samples),
        }
    }

    // Recorded samples as little-endian PCM16 bytes.
    fn pcm16(self) -> String {
        gfx_audio_pcm16_bytes(self.samples)
    }

    // 63-bit FNV-1a hash of the recorded samples (0 before any write).
    fn hash_value(self) -> Int {
        self.hash & 0x7FFFFFFFFFFFFFFF
    }
}
