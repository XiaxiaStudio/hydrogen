// Shared helpers for the example games (argument parsing, headless loop
// support, checkpoint printing).  Games import gfx.hy and x11.hy themselves.
import "../../stdlib/gfx/gfx.hy"

struct GameArgs {
    headless: Bool,
    interactive: Bool,
    frames: Int,
    script_path: String,
    checkpoints: String,
    out_dir: String,
    seed: Int,
    fps: Int,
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
//   --interactive         open an X11 window (requires --include x11_min.h --link X11)
//   --frames N            number of headless frames (default per game)
//   --script PATH         input script file (headless)
//   --checkpoints SPEC    frame snapshots: "0,15,30" or "all" (default per game)
//   --out DIR             write PNG snapshots of checkpoint frames into DIR
//   --seed N              deterministic seed
//   --fps N               interactive frame rate (default 30)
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
        } else if arg == "--frames" || arg == "--script" || arg == "--checkpoints" ||
            arg == "--out" || arg == "--seed" || arg == "--fps" {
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
