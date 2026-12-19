// Deterministic golden test for the pure-H audio engine (stdlib/gfx/audio.hy):
// generated clips, in-memory WAV -> AudioClip, mixer/voice volume/pan/clip/
// loop/fade/rate behaviour, soft sink recording and hashes.  No FFI and no
// audio device are involved (runs on the native ARM64 backend; pure H only).
import "../../stdlib/gfx/gfx.hy"

fn ga_u16(v: Int) -> Array<Int> {
    [v & 0xFF, (v >> 8) & 0xFF]
}

fn ga_u32(v: Int) -> Array<Int> {
    [v & 0xFF, (v >> 8) & 0xFF, (v >> 16) & 0xFF, (v >> 24) & 0xFF]
}

fn ga_ascii(s: String) -> Array<Int> {
    var out: Array<Int> = []
    for ch in s {
        out.push(gfx_byte_value(ch))
    }
    out
}

fn ga_push_all(dst: Array<Int>, src: Array<Int>) -> Array<Int> {
    var out: Array<Int> = dst.slice(0, dst.len())
    for x in src {
        out.push(x)
    }
    out
}

// Build a PCM16 WAV byte string in memory (mono/stereo, 16-bit).
fn ga_wav(channels: Int, rate: Int, samples: Array<Int>) -> String {
    var b: Array<Int> = []
    b = ga_push_all(b, ga_ascii("RIFF"))
    b = ga_push_all(b, ga_u32(36 + samples.len() * 2))
    b = ga_push_all(b, ga_ascii("WAVE"))
    b = ga_push_all(b, ga_ascii("fmt "))
    b = ga_push_all(b, ga_u32(16))
    b = ga_push_all(b, ga_u16(1))
    b = ga_push_all(b, ga_u16(channels))
    b = ga_push_all(b, ga_u32(rate))
    b = ga_push_all(b, ga_u32(rate * channels * 2))
    b = ga_push_all(b, ga_u16(channels * 2))
    b = ga_push_all(b, ga_u16(16))
    b = ga_push_all(b, ga_ascii("data"))
    b = ga_push_all(b, ga_u32(samples.len() * 2))
    for s in samples {
        let v = s & 0xFFFF
        b.push(v & 0xFF)
        b.push( (v >> 8) & 0xFF)
    }
    gfx_bytes_to_string(b)
}

fn ga_max_abs(samples: Array<Int>) -> Int {
    var m = 0
    for s in samples {
        let a = if s < 0 {-s } else { s }
        if a > m {
            m = a
        }
    }
    m
}

fn ga_min_val(samples: Array<Int>) -> Int {
    var m = 0
    for s in samples {
        if s < m {
            m = s
        }
    }
    m
}

fn ga_ch_max(samples: Array<Int>, ch: Int) -> Int {
    var m = 0
    var i = ch
    while i < samples.len() {
        let a = if samples[i] < 0 {-samples[i] } else { samples[i] }
        if a > m {
            m = a
        }
        i += 2
    }
    m
}

fn ga_arr_eq(a: Array<Int>, b: Array<Int>) -> Bool {
    if a.len() != b.len() {
        return false
    }
    var i = 0
    while i < a.len() {
        if a[i] != b[i] {
            return false
        }
        i += 1
    }
    true
}

fn ga_voice(bank: Array<AudioClip>, volume: Int, pan: Int, frames: Int) -> AudioRender {
    var m = AudioMixer::new()
    m = m.register(gfx_audio_voice_new(0, volume, pan, false))
    m.render(bank, frames)
}

fn ga_demo(clips: Array<AudioClip>) -> AudioRender {
    var m = AudioMixer::new()
    m = m.register(gfx_audio_voice_tuned(0, 100,-25, false, 100, 20, 40))
    m = m.register(gfx_audio_voice_tuned(1, 60, 40, true, 150, 0, 0))
    m.render(clips, 200)
}

fn main() -> Int {
    // Generated clips.
    let tone = gfx_audio_tone(440, 100, 100, 0)
    let beep = gfx_audio_beep(880, 50)
    let noise = gfx_audio_noise(100, 123, 60, 5)
    let notes = gfx_audio_notes( [440, 660, 0], 60, 50, 5)
    println("clips: tone frames={} hash={}", tone.frames, gfx_hex64(gfx_audio_clip_hash(tone)))
    println("clips: beep frames={} hash={}", beep.frames, gfx_hex64(gfx_audio_clip_hash(beep)))
    println("clips: noise frames={} hash={} nonsilent={}", noise.frames,
        gfx_hex64(gfx_audio_clip_hash(noise)), ga_max_abs(noise.samples) > 0)
    println("clips: notes frames={} hash={}", notes.frames, gfx_hex64(gfx_audio_clip_hash(notes)))

    // In-memory WAV decode -> AudioClip -> mixer.
    let mono_wav = ga_wav(1, 44100, [1000,-1000, 2000,-2000])
    match gfx_wav_decode(mono_wav) {
        Result::Ok(w) => {
            let c = gfx_audio_clip_from_wav(w)
            println("wav: mono frames={} rate={} ch={} hash={}", c.frames, c.rate, c.channels,
                gfx_hex64(gfx_audio_clip_hash(c)))
            var bank: Array<AudioClip> = []
            bank.push(c)
            let out = ga_voice(bank, 100, 0, 4)
            let expect: Array<Int> = [1000, 1000,-1000,-1000, 2000, 2000,-2000,-2000]
            println("wav: mono_mix equal={} voices_left={}", ga_arr_eq(out.samples, expect),
                out.mixer.voices.len())
        }
        Result::Err(e) => {
            println("wav: mono decode error={}", e)
        }
    }
    let stereo_wav = ga_wav(2, 48000, [100,-100, 200,-200, 300,-300])
    match gfx_wav_decode(stereo_wav) {
        Result::Ok(w) => {
            let c = gfx_audio_clip_from_wav(w)
            println("wav: stereo frames={} rate={} ch={} hash={}", c.frames, c.rate, c.channels,
                gfx_hex64(gfx_audio_clip_hash(c)))
            var bank: Array<AudioClip> = []
            bank.push(c)
            var m = AudioMixer::with_rate(48000)
            m = m.register(m.voice(0, 100, 0, false))
            let out = m.render(bank, 3)
            let expect: Array<Int> = [100,-100, 200,-200, 300,-300]
            println("wav: stereo_mix equal={} hash={} voices_left={}",
                ga_arr_eq(out.samples, expect), gfx_hex64(gfx_audio_hash_samples(out.samples)),
                out.mixer.voices.len())
        }
        Result::Err(e) => {
            println("wav: stereo decode error={}", e)
        }
    }

    // Mixer determinism (two fresh mixers, same clips/voices).
    var demo_clips: Array<AudioClip> = []
    demo_clips.push(tone)
    demo_clips.push(beep)
    let d1 = ga_demo(demo_clips)
    let d2 = ga_demo(demo_clips)
    let h1 = gfx_audio_hash_samples(d1.samples)
    let h2 = gfx_audio_hash_samples(d2.samples)
    println("mix: determinism frames={} h1={} h2={} equal={}", d1.samples.len() / 2, gfx_hex64(h1),
        gfx_hex64(h2), h1 == h2)

    // Volume / pan / clipping.
    var flat: Array<Int> = []
    var fi = 0
    while fi < 100 {
        flat.push(1000)
        fi += 1
    }
    var flat_bank: Array<AudioClip> = []
    flat_bank.push(AudioClip { rate: 44100, channels: 1, frames: 100, samples: flat })
    let full = ga_voice(flat_bank, 100, 0, 100)
    let half = ga_voice(flat_bank, 50, 0, 100)
    let zero = ga_voice(flat_bank, 0, 0, 100)
    println("mix: volume full={} half={} zero={}", ga_max_abs(full.samples),
        ga_max_abs(half.samples), ga_max_abs(zero.samples))
    let pleft = ga_voice(flat_bank, 100,-100, 100)
    let pcenter = ga_voice(flat_bank, 100, 0, 100)
    let pright = ga_voice(flat_bank, 100, 100, 100)
    println("mix: pan left={} center={} right={}",
        "(" + str(ga_ch_max(pleft.samples, 0)) + "," + str(ga_ch_max(pleft.samples, 1)) + ")",
        "(" + str(ga_ch_max(pcenter.samples, 0)) + "," + str(ga_ch_max(pcenter.samples, 1)) + ")",
        "(" + str(ga_ch_max(pright.samples, 0)) + "," + str(ga_ch_max(pright.samples, 1)) + ")")

    var loud_pos: Array<Int> = []
    var loud_neg: Array<Int> = []
    var li = 0
    while li < 10 {
        loud_pos.push(30000)
        loud_neg.push(-30000)
        li += 1
    }
    var loud_bank: Array<AudioClip> = []
    loud_bank.push(AudioClip { rate: 44100, channels: 1, frames: 10, samples: loud_pos })
    loud_bank.push(AudioClip { rate: 44100, channels: 1, frames: 10, samples: loud_neg })
    let single = ga_voice(loud_bank, 100, 0, 10)
    var mpos = AudioMixer::new()
    mpos = mpos.register(gfx_audio_voice_new(0, 100, 0, false))
    mpos = mpos.register(gfx_audio_voice_new(0, 100, 0, false))
    mpos = mpos.register(gfx_audio_voice_new(0, 100, 0, false))
    let pos_out = mpos.render(loud_bank, 10)
    var mneg = AudioMixer::new()
    mneg = mneg.register(gfx_audio_voice_new(1, 100, 0, false))
    mneg = mneg.register(gfx_audio_voice_new(1, 100, 0, false))
    mneg = mneg.register(gfx_audio_voice_new(1, 100, 0, false))
    let neg_out = mneg.render(loud_bank, 10)
    println("mix: clip single={} hi={} lo={}", ga_max_abs(single.samples),
        ga_max_abs(pos_out.samples), ga_min_val(neg_out.samples))

    // Loop.
    var loop_bank: Array<AudioClip> = []
    loop_bank.push(AudioClip { rate: 44100, channels: 1, frames: 4, samples: [100, 200, 300, 400] })
    var ml = AudioMixer::new()
    ml = ml.register(gfx_audio_voice_new(0, 100, 0, true))
    let loop_out = ml.render(loop_bank, 10)
    let loop_exp: Array<Int> = [100, 100, 200, 200, 300, 300, 400, 400, 100, 100, 200, 200,
        300, 300, 400, 400, 100, 100, 200, 200]
    println("mix: loop equal={} frames={} voices_left={} hash={}",
        ga_arr_eq(loop_out.samples, loop_exp), loop_out.samples.len() / 2,
        loop_out.mixer.voices.len(), gfx_hex64(gfx_audio_hash_samples(loop_out.samples)))

    // Fade in / out.
    var hundred: Array<Int> = []
    var hi = 0
    while hi < 100 {
        hundred.push(1000)
        hi += 1
    }
    var fade_bank: Array<AudioClip> = []
    fade_bank.push(AudioClip { rate: 44100, channels: 1, frames: 100, samples: hundred })
    var mfi = AudioMixer::new()
    mfi = mfi.register(gfx_audio_voice_tuned(0, 100, 0, false, 100, 10, 0))
    let fi_out = mfi.render(fade_bank, 100)
    var mfo = AudioMixer::new()
    mfo = mfo.register(gfx_audio_voice_tuned(0, 100, 0, false, 100, 0, 10))
    let fo_out = mfo.render(fade_bank, 100)
    println("mix: fade first={} peak={} last={} voices_left={}",
        fi_out.samples[0], ga_max_abs(fi_out.samples), fo_out.samples[198],
        fi_out.mixer.voices.len() + fo_out.mixer.voices.len())

    // Playback rate (nearest neighbour): 200% skips every other frame, 50% holds each frame twice.
    var rate_bank: Array<AudioClip> = []
    rate_bank.push(AudioClip { rate: 44100, channels: 1, frames: 8, samples: [0, 1000, 2000, 3000, 4000, 5000, 6000, 7000] })
    var mr200 = AudioMixer::new()
    mr200 = mr200.register(gfx_audio_voice_tuned(0, 100, 0, false, 200, 0, 0))
    let r200 = mr200.render(rate_bank, 4)
    var mr50 = AudioMixer::new()
    mr50 = mr50.register(gfx_audio_voice_tuned(0, 100, 0, false, 50, 0, 0))
    let r50 = mr50.render(rate_bank, 4)
    let exp200: Array<Int> = [0, 0, 2000, 2000, 4000, 4000, 6000, 6000]
    let exp50: Array<Int> = [0, 0, 0, 0, 1000, 1000, 1000, 1000]
    println("mix: rate r200={} r50={} h200={} h50={}", ga_arr_eq(r200.samples, exp200),
        ga_arr_eq(r50.samples, exp50), gfx_hex64(gfx_audio_hash_samples(r200.samples)),
        gfx_hex64(gfx_audio_hash_samples(r50.samples)))

    // Soft sink: two writes match one direct render of the same total frames.
    var sink_bank: Array<AudioClip> = []
    sink_bank.push(gfx_audio_tone(660, 80, 90, 4))
    var msink = AudioMixer::new()
    msink = msink.register(gfx_audio_voice_tuned(0, 80, 20, false, 100, 0, 0))
    var sink = AudioSoftSink::new(msink)
    sink = sink.write(sink_bank, 100)
    sink = sink.write(sink_bank, 100)
    var mdirect = AudioMixer::new()
    mdirect = mdirect.register(gfx_audio_voice_tuned(0, 80, 20, false, 100, 0, 0))
    let direct = mdirect.render(sink_bank, 200)
    let direct_hash = gfx_audio_hash_samples(direct.samples)
    println("sink: frames={} writes={} len={} pcm_len={} hash={} direct={} equal={}",
        sink.frames, sink.writes, sink.samples.len(), sink.pcm16().len(),
        gfx_hex64(sink.hash_value()), gfx_hex64(direct_hash),
        ga_arr_eq(sink.samples, direct.samples) && sink.hash_value() == direct_hash)
    println("hash: loop={} pcm_bytes={}", gfx_hex64(gfx_audio_hash_samples(loop_exp)),
        gfx_audio_pcm16_bytes( [1000,-1000]).len())
    0
}
