// Pure-H self-test for the gfx audio engine (stdlib/gfx/audio.hy).
// No FFI, no audio device and no flags are needed:
//   ./build/hydrogen run tests/games/audio_selftest.hy
// Output lines are stable and parsed by tests/games/run_game_tests.py; the
// full stdout is also compared against golden/audio_selftest.out.
import "../../stdlib/gfx/gfx.hy"

fn audio_max_abs(samples: Array<Int>) -> Int {
    var m = 0
    for s in samples {
        let a = if s < 0 {-s } else { s }
        if a > m {
            m = a
        }
    }
    m
}

fn audio_min_val(samples: Array<Int>) -> Int {
    var m = 0
    for s in samples {
        if s < m {
            m = s
        }
    }
    m
}

fn audio_max_left(samples: Array<Int>) -> Int {
    var m = 0
    var i = 0
    while i + 1 < samples.len() {
        let v = samples[i]
        let a = if v < 0 {-v } else { v }
        if a > m {
            m = a
        }
        i += 2
    }
    m
}

fn audio_max_right(samples: Array<Int>) -> Int {
    var m = 0
    var i = 0
    while i + 1 < samples.len() {
        let v = samples[i + 1]
        let a = if v < 0 {-v } else { v }
        if a > m {
            m = a
        }
        i += 2
    }
    m
}

fn audio_arr_eq(a: Array<Int>, b: Array<Int>) -> Bool {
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

fn audio_one_voice(
    bank: Array<AudioClip>, volume: Int, pan: Int, looping: Bool, frames: Int,
) -> AudioRender {
    var m = AudioMixer::new()
    m = m.register(gfx_audio_voice_new(0, volume, pan, looping))
    m.render(bank, frames)
}

fn audio_demo_render(clips: Array<AudioClip>) -> Array<Int> {
    var m = AudioMixer::new()
    m = m.register(gfx_audio_voice_tuned(0, 100,-25, false, 100, 20, 40))
    m = m.register(gfx_audio_voice_tuned(1, 60, 40, true, 150, 0, 0))
    let out = m.render(clips, 200)
    out.samples
}

fn main() -> Int {
    // --- Generated clips -----------------------------------------------------
    let tone = gfx_audio_tone(440, 100, 100, 0)
    let tone2 = gfx_audio_tone(440, 100, 100, 0)
    println("clip: tone frames={} len={} hash={} same={}", tone.frames, tone.samples.len(),
        gfx_hex64(gfx_audio_clip_hash(tone)),
        gfx_audio_clip_hash(tone) == gfx_audio_clip_hash(tone2))
    let beep = gfx_audio_beep(880, 50)
    println("clip: beep frames={} hash={}", beep.frames, gfx_hex64(gfx_audio_clip_hash(beep)))
    let noise = gfx_audio_noise(100, 123, 60, 5)
    println("clip: noise frames={} hash={} nonsilent={}", noise.frames,
        gfx_hex64(gfx_audio_clip_hash(noise)), audio_max_abs(noise.samples) > 0)
    let notes = gfx_audio_notes( [440, 660, 0], 60, 50, 5)
    println("clip: notes frames={} hash={}", notes.frames, gfx_hex64(gfx_audio_clip_hash(notes)))

    // --- WAV clips -> mixer --------------------------------------------------
    match gfx_audio_load_wav("tests/games/assets/wav_mono.wav") {
        Result::Ok(c) => {
            println("clip: wav_mono frames={} len={} rate={} ch={} hash={}", c.frames,
                c.samples.len(), c.rate, c.channels, gfx_hex64(gfx_audio_clip_hash(c)))
            var bank: Array<AudioClip> = []
            bank.push(c)
            let out = audio_one_voice(bank, 100, 0, false, 16)
            println("mix: wav_mono hash={} voices_left={}",
                gfx_hex64(gfx_audio_hash_samples(out.samples)), out.mixer.voices.len())
        }
        Result::Err(e) => {
            println("clip: wav_mono error={}", e)
        }
    }
    match gfx_audio_load_wav("tests/games/assets/wav_stereo.wav") {
        Result::Ok(c) => {
            println("clip: wav_stereo frames={} len={} rate={} ch={} hash={}", c.frames,
                c.samples.len(), c.rate, c.channels, gfx_hex64(gfx_audio_clip_hash(c)))
            var bank: Array<AudioClip> = []
            bank.push(c)
            var m48 = AudioMixer::with_rate(48000)
            m48 = m48.register(m48.voice(0, 100, 0, false))
            let o48 = m48.render(bank, 12)
            println("mix: wav_stereo_48k first={} last={} voices_left={} hash={}",
                o48.samples[0], o48.samples[23], o48.mixer.voices.len(),
                gfx_hex64(gfx_audio_hash_samples(o48.samples)))
            var m44 = AudioMixer::new()
            m44 = m44.register(gfx_audio_voice_new(0, 100, 0, false))
            let o44 = m44.render(bank, 13)
            println("mix: wav_stereo_44k hash={} voices_left={}",
                gfx_hex64(gfx_audio_hash_samples(o44.samples)), o44.mixer.voices.len())
        }
        Result::Err(e) => {
            println("clip: wav_stereo error={}", e)
        }
    }

    // --- Mixer determinism ---------------------------------------------------
    var demo_clips: Array<AudioClip> = []
    demo_clips.push(tone)
    demo_clips.push(beep)
    let d1 = audio_demo_render(demo_clips)
    let d2 = audio_demo_render(demo_clips)
    let h1 = gfx_audio_hash_samples(d1)
    let h2 = gfx_audio_hash_samples(d2)
    println("mix: deterministic frames={} h1={} h2={} eq={}", d1.len() / 2, gfx_hex64(h1),
        gfx_hex64(h2), h1 == h2)

    // --- Volume / pan --------------------------------------------------------
    var flat: Array<Int> = []
    var fi = 0
    while fi < 100 {
        flat.push(1000)
        fi += 1
    }
    var flat_bank: Array<AudioClip> = []
    flat_bank.push(AudioClip { rate: 44100, channels: 1, frames: 100, samples: flat })
    let full = audio_one_voice(flat_bank, 100, 0, false, 100)
    let half = audio_one_voice(flat_bank, 50, 0, false, 100)
    let zero = audio_one_voice(flat_bank, 0, 0, false, 100)
    println("mix: volume full={} half={} zero={}", audio_max_abs(full.samples),
        audio_max_abs(half.samples), audio_max_abs(zero.samples))
    let pleft = audio_one_voice(flat_bank, 100,-100, false, 100)
    let pcenter = audio_one_voice(flat_bank, 100, 0, false, 100)
    let pright = audio_one_voice(flat_bank, 100, 100, false, 100)
    println("mix: pan left_l={} left_r={} center_l={} center_r={} right_l={} right_r={}",
        audio_max_left(pleft.samples), audio_max_right(pleft.samples),
        audio_max_left(pcenter.samples), audio_max_right(pcenter.samples),
        audio_max_left(pright.samples), audio_max_right(pright.samples))

    // --- Clipping / saturation ----------------------------------------------
    var loud_pos: Array<Int> = []
    var loud_neg: Array<Int> = []
    var li = 0
    while li < 100 {
        loud_pos.push(30000)
        loud_neg.push(-30000)
        li += 1
    }
    var loud_bank: Array<AudioClip> = []
    loud_bank.push(AudioClip { rate: 44100, channels: 1, frames: 100, samples: loud_pos })
    loud_bank.push(AudioClip { rate: 44100, channels: 1, frames: 100, samples: loud_neg })
    let single = audio_one_voice(loud_bank, 100, 0, false, 10)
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
    println("mix: clip single={} hi={} lo={} pos_hash={} neg_hash={}",
        audio_max_abs(single.samples), audio_max_abs(pos_out.samples),
        audio_min_val(neg_out.samples), gfx_hex64(gfx_audio_hash_samples(pos_out.samples)),
        gfx_hex64(gfx_audio_hash_samples(neg_out.samples)))

    // --- Looping -------------------------------------------------------------
    var loop_src: Array<Int> = [100, 200, 300, 400]
    var loop_bank: Array<AudioClip> = []
    loop_bank.push(AudioClip { rate: 44100, channels: 1, frames: 4, samples: loop_src })
    var ml = AudioMixer::new()
    ml = ml.register(gfx_audio_voice_new(0, 100, 0, true))
    let loop_out = ml.render(loop_bank, 10)
    let loop_exp: Array<Int> = [100, 100, 200, 200, 300, 300, 400, 400, 100, 100, 200, 200,
        300, 300, 400, 400, 100, 100, 200, 200]
    println("mix: loop eq={} voices_left={} hash={}", audio_arr_eq(loop_out.samples, loop_exp),
        loop_out.mixer.voices.len(), gfx_hex64(gfx_audio_hash_samples(loop_out.samples)))

    // --- Fade in / fade out --------------------------------------------------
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
    println("mix: fade_in first={} first_r={} peak={} voices_left={}", fi_out.samples[0],
        fi_out.samples[1], audio_max_abs(fi_out.samples), fi_out.mixer.voices.len())
    var mfo = AudioMixer::new()
    mfo = mfo.register(gfx_audio_voice_tuned(0, 100, 0, false, 100, 0, 10))
    let fo_out = mfo.render(fade_bank, 100)
    println("mix: fade_out peak={} last={} last_r={} voices_left={}", audio_max_abs(fo_out.samples),
        fo_out.samples[198], fo_out.samples[199], fo_out.mixer.voices.len())

    // --- Playback rate (nearest-neighbour) ----------------------------------
    var ramp: Array<Int> = [0, 1000, 2000, 3000, 4000, 5000, 6000, 7000]
    var rate_bank: Array<AudioClip> = []
    rate_bank.push(AudioClip { rate: 44100, channels: 1, frames: 8, samples: ramp })
    var mr200 = AudioMixer::new()
    mr200 = mr200.register(gfx_audio_voice_tuned(0, 100, 0, false, 200, 0, 0))
    let r200 = mr200.render(rate_bank, 4)
    let exp200: Array<Int> = [0, 0, 2000, 2000, 4000, 4000, 6000, 6000]
    var mr50 = AudioMixer::new()
    mr50 = mr50.register(gfx_audio_voice_tuned(0, 100, 0, false, 50, 0, 0))
    let r50 = mr50.render(rate_bank, 4)
    let exp50: Array<Int> = [0, 0, 0, 0, 1000, 1000, 1000, 1000]
    println("mix: rate r200_eq={} r50_eq={} h200={} h50={}", audio_arr_eq(r200.samples, exp200),
        audio_arr_eq(r50.samples, exp50), gfx_hex64(gfx_audio_hash_samples(r200.samples)),
        gfx_hex64(gfx_audio_hash_samples(r50.samples)))

    // --- Soft sink recorder --------------------------------------------------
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
    println("sink: frames={} writes={} len={} pcm_len={} hash={} direct_hash={} eq={} hash_eq={}",
        sink.frames, sink.writes, sink.samples.len(), sink.pcm16().len(),
        gfx_hex64(sink.hash_value()), gfx_hex64(direct_hash),
        audio_arr_eq(sink.samples, direct.samples), sink.hash_value() == direct_hash)

    // --- Hash helpers --------------------------------------------------------
    let hh = gfx_audio_hash_samples(loop_exp)
    println("hash: samples={} empty={} init={}", gfx_hex64(hh), gfx_hex64(gfx_audio_hash_samples( [])),
        gfx_hex64(gfx_audio_hash_init() & 0x7FFFFFFFFFFFFFFF))
    0
}
