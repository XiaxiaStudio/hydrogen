// Shared helpers for the example games (argument parsing, headless loop
// support, checkpoint printing, optional audio hooks).  Games import gfx.hy
// and the portable backend (backend.hy) themselves; game_common uses the
// portable audio API (ALSA on Linux, WinMM on Windows; "null" is a silent
// sink on both) for the optional `--audio` SFX backend.
import "../../stdlib/gfx/gfx.hy"
import "../../stdlib/gfx/backend.hy"

struct GameArgs {
    headless: Bool,
    interactive: Bool,
    frames: Int,
    script_path: String,
    checkpoints: String,
    out_dir: String,
    seed: Int,
    fps: Int,
    audio: Bool,
    audio_device: String,
    help: Bool,
}

fn game_arg_int(v: String, what: String) -> Result<Int, String> {
    match v.parse_int() {
        Option::Some(n) => Result::Ok(n),
        Option::None => Result::Err(what + " expects an integer, got '" + v + "'"),
    }
}

// Parse common example-game arguments:
//   --headless            force headless mode (default)
//   --interactive         open a window (X11 on Linux: --include x11_min.h --link X11;
//                         User32/GDI on Windows: --include win32_min.h --link user32 --link gdi32 --link winmm)
//   --frames N            number of headless frames (default per game)
//   --script PATH         input script file (headless)
//   --checkpoints SPEC    frame snapshots: "0,15,30" or "all" (default per game)
//   --out DIR             write PNG snapshots of checkpoint frames into DIR
//   --seed N              deterministic seed
//   --fps N               interactive frame rate (default 30)
//   --audio               enable generated SFX (ALSA on Linux, WinMM on Windows; opened only with this flag)
//   --audio-device NAME   audio device for --audio (default "default";
//                         "null" = silent sink without hardware)
//   --help                print usage
fn game_parse_args(
    argv: Array<String>, default_frames: Int, default_checkpoints: String, default_seed: Int,
    default_fps: Int,
) -> Result<GameArgs, String> {
    var headless = true
    var interactive = false
    var frames = default_frames
    var script_path = ""
    var checkpoints = default_checkpoints
    var out_dir = ""
    var seed = default_seed
    var fps = default_fps
    var audio = false
    var audio_device = "default"
    var help = false
    var i = 1
    while i < argv.len() {
        let arg = argv[i]
        if arg == "--headless" {
            interactive = false
            headless = true
            i += 1
        } else if arg == "--interactive" {
            interactive = true
            headless = false
            i += 1
        } else if arg == "--help" || arg == "-h" {
            help = true
            i += 1
        } else if arg == "--audio" {
            audio = true
            i += 1
        } else if arg == "--frames" || arg == "--script" || arg == "--checkpoints" ||
            arg == "--out" || arg == "--seed" || arg == "--fps" || arg == "--audio-device" {
            if i + 1 >= argv.len() {
                return Result::Err("option " + arg + " needs a value")
            }
            let val = argv[i + 1]
            if arg == "--frames" {
                let n = game_arg_int(val, "--frames")?
                if n < 1 || n > 10000000 {
                    return Result::Err("--frames must be between 1 and 10000000")
                }
                frames = n
            } else if arg == "--script" {
                script_path = val
            } else if arg == "--checkpoints" {
                checkpoints = val
            } else if arg == "--out" {
                out_dir = val
            } else if arg == "--seed" {
                seed = game_arg_int(val, "--seed")?
            } else if arg == "--fps" {
                let n = game_arg_int(val, "--fps")?
                if n < 1 || n > 240 {
                    return Result::Err("--fps must be between 1 and 240")
                }
                fps = n
            } else if arg == "--audio-device" {
                if val.len() == 0 {
                    return Result::Err("--audio-device needs a non-empty device name")
                }
                audio_device = val
                audio = true
            }
            i += 2
        } else {
            return Result::Err("unknown argument '" + arg + "' (try --help)")
        }
    }
    Result::Ok(GameArgs {
            headless: headless,
            interactive: interactive,
            frames: frames,
            script_path: script_path,
            checkpoints: checkpoints,
            out_dir: out_dir,
            seed: seed,
            fps: fps,
            audio: audio,
            audio_device: audio_device,
            help: help,
        })
}

// Load the input script: --script file when given, otherwise `default_text`.
fn game_load_script(args: GameArgs, default_text: String) -> Result<InputScript, String> {
    if args.script_path.len() > 0 {
        return gfx_input_script_from_file(args.script_path)
    }
    gfx_input_script_parse(default_text)
}

fn game_nothing() -> Unit {
}

// Deterministic 31-bit LCG step (shared by the example games).
fn game_rng_next(state: Int) -> Int {
    (state * 1103515245 + 12345) & 0x7FFFFFFF
}

// Headless checkpoint: print "frame=<n> size=<w>x<h> hash=<16 hex>" and, when
// out_dir is non-empty, write "<out_dir>/<prefix>-<frame:04>.png".
fn game_emit_checkpoint(
    canvas: Canvas, frame: Int, out_dir: String, prefix: String,
) -> Result<Unit, String> {
    let h = canvas.hash()
    if out_dir.len() > 0 {
        let path = gfx_capture_path(out_dir, prefix, frame)
        match canvas.save_png(path) {
            Result::Ok(_) => {}
            Result::Err(e) => {
                return Result::Err(e)
            }
        }
    }
    println("frame={} size={}x{} hash={}", frame, canvas.w, canvas.h, gfx_hex64(h))
    Result::Ok(game_nothing())
}

// Add a UTF-8 string as raw bytes where needed (used by tests/examples for
// deterministic text output).  Kept tiny so examples do not import bytes.hy.
fn game_arg_is_flag(a: String) -> Bool {
    a.len() >= 2 && a[0] == "-" && a[1] == "-"
}

// ---------------------------------------------------------------------------
// Optional audio: generated SFX + ALSA output (only active with --audio)
// ---------------------------------------------------------------------------
//
// All sound effects are synthesised deterministically in pure H (audio.hy);
// no audio files are needed.  Default runs never open ALSA, never touch the
// mixer and produce byte-identical output to runs without audio.  With
// `--audio` (or `--audio-device NAME`) headless runs queue GAME_AUDIO_RATE /
// fps stereo output frames per game frame, while interactive runs queue the
// number of frames covering the elapsed wall-clock time; frames are mixed from
// the active voices and written to the ALSA PCM device.  Headless audio runs
// also print one deterministic `audio frames=N hash=<16 hex>` summary line.
//
// The clip bank lives outside GameAudio and is passed read-only to
// game_audio_pump: render() borrows the clip array, so the PCM samples are
// never copied in the audio loop (value semantics otherwise deep-clone).

const GAME_AUDIO_RATE: Int = 44100
const GAME_AUDIO_LATENCY_MS: Int = 80

// SFX clip indices in game_sfx_bank().
const GAME_SFX_EAT: Int = 0
const GAME_SFX_MOVE: Int = 1
const GAME_SFX_CLEAR: Int = 2
const GAME_SFX_PADDLE: Int = 3
const GAME_SFX_WIN: Int = 4
const GAME_SFX_LOSE: Int = 5
const GAME_SFX_OVER: Int = 6

struct GameAudio {
    enabled: Bool,
    audio: GfxAudioOut,
    mixer: AudioMixer,
    frames: Int,
    hash: Int,
    failed: Bool,
    error: String,
}

// Audio disabled: never opens a device, pump/play are no-ops.
fn game_audio_off() -> GameAudio {
    GameAudio {
        enabled: false,
        audio: gfx_audio_off_value(),
        mixer: AudioMixer::new(),
        frames: 0,
        hash: gfx_audio_hash_init(),
        failed: false,
        error: "",
    }
}

// Open the ALSA PCM device for SFX playback.  Returns a clear Err (never
// panics) when no usable device is available.
fn game_audio_start(device: String, rate: Int) -> Result<GameAudio, String> {
    match gfx_audio_open(device, rate, GAME_AUDIO_LATENCY_MS) {
        Result::Ok(h) => Result::Ok(GameAudio {
                enabled: true,
                audio: h,
                mixer: AudioMixer::new(),
                frames: 0,
                hash: gfx_audio_hash_init(),
                failed: false,
                error: "",
            }),
        Result::Err(e) => Result::Err(e),
    }
}

// Start audio according to parsed arguments: disabled (no device opened) when
// --audio was not given, otherwise open --audio-device (default "default").
fn game_audio_setup(args: GameArgs) -> Result<GameAudio, String> {
    if !args.audio {
        return Result::Ok(game_audio_off())
    }
    game_audio_start(args.audio_device, GAME_AUDIO_RATE)
}

// Deterministic generated SFX bank (mono 44.1 kHz clips; see the GAME_SFX_*
// indices above).
fn game_sfx_bank() -> Array<AudioClip> {
    var clips: Array<AudioClip> = []
    clips.push(gfx_audio_tone(880, 70, 55, 4)) // eat
    clips.push(gfx_audio_tone(440, 45, 45, 3)) // move / rotate / restart
    clips.push(gfx_audio_noise(110, 20251219, 45, 8)) // line clear
    clips.push(gfx_audio_tone(620, 40, 50, 2)) // paddle / goal
    clips.push(gfx_audio_notes( [523, 659, 784, 1046], 90, 55, 6)) // win
    clips.push(gfx_audio_notes( [392, 330, 262, 196], 100, 55, 6)) // lose
    clips.push(gfx_audio_tone(220, 160, 55, 8)) // game over
    clips
}

// Output frames rendered per game frame (rate / fps) -- used by the
// deterministic headless runs.
fn game_audio_frames_per_tick(args: GameArgs) -> Int {
    let n = GAME_AUDIO_RATE / args.fps
    if n < 1 {
        return 1
    }
    n
}

// Output frames covering `ms` milliseconds of real time (clamped to 1..500
// ms) -- used by the interactive loops so audio follows the wall clock even if
// a frame takes longer than 1000 / fps.
fn game_audio_frames_for_ms(ms: Int) -> Int {
    var m = ms
    if m < 1 {
        m = 1
    }
    if m > 500 {
        m = 500
    }
    (m * GAME_AUDIO_RATE) / 1000
}

// Queue a one-shot SFX at `pan` (-100 left .. 0 center .. +100 right); volume
// 80 is baked in (mixer voice volume).  No-op when audio is disabled.
fn game_audio_play(a: GameAudio, clip: Int, pan: Int) -> GameAudio {
    if !a.enabled {
        return a
    }
    var na = a
    na.mixer = a.mixer.register(gfx_audio_voice_new(clip, 80, pan, false))
    na
}

// Mix `frames` stereo frames from the active voices and write them to ALSA.
// On a write error the failure is recorded (`failed`/`error`) and playback
// stops (enabled = false); the caller reports it and returns 1.
fn game_audio_pump(a: GameAudio, clips: Array<AudioClip>, frames: Int) -> GameAudio {
    if !a.enabled || frames <= 0 {
        return a
    }
    var na = a
    let out = a.mixer.render(clips, frames)
    na.mixer = out.mixer
    na.hash = gfx_audio_hash_update(na.hash, out.samples)
    match gfx_audio_write(a.audio, out.samples) {
        Result::Ok(n) => {
            na.frames += n
        }
        Result::Err(e) => {
            na.failed = true
            na.error = e
            na.enabled = false
        }
    }
    na
}

// Drain and close the PCM device.  Returns "" on success, otherwise the error
// message (write failure recorded earlier or a drain error).
fn game_audio_finish(a: GameAudio) -> String {
    var err = ""
    if a.audio.open {
        match gfx_audio_drain(a.audio) {
            Result::Ok(_) => {}
            Result::Err(e) => {
                err = e
            }
        }
        gfx_audio_close(a.audio)
    }
    if err.len() == 0 && a.failed {
        err = a.error
    }
    err
}

// Deterministic one-line audio summary:
//   "audio frames=<n> hash=<16 hex>"
fn game_audio_summary(a: GameAudio) -> String {
    "audio frames=" + str(a.frames) + " hash=" + gfx_hex64(a.hash & 0x7FFFFFFFFFFFFFFF)
}
