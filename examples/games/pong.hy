// Hydrogen Pong -- example 2D game for the gfx library.
//
// Run headless (deterministic, default):
//   ./build/hydrogen run examples/games/pong.hy --include stdlib/gfx/x11_min.h --link X11 -- --frames 200
// Run with an X11 window on a desktop:
//   ./build/hydrogen run examples/games/pong.hy --include stdlib/gfx/x11_min.h --link X11 -- --interactive
//
// Controls (interactive): Up/Down or W/S move the left paddle, R restarts after
// a match, Esc quits.  The right paddle is a deterministic AI.  First to 5 wins.
import "../../stdlib/gfx/gfx.hy"
import "../../stdlib/gfx/backend.hy"
import "game_common.hy"

const PONG_W: Int = 320
const PONG_H: Int = 200
const PONG_BALL: Int = 6
const PONG_PADDLE_W: Int = 6
const PONG_PADDLE_H: Int = 36
const PONG_LEFT_X: Int = 12
const PONG_RIGHT_X: Int = 302
const PONG_PADDLE_SPEED: Int = 4
const PONG_AI_SPEED: Int = 2
const PONG_BALL_SPEED: Int = 3
const PONG_WIN_SCORE: Int = 5
const PONG_DEFAULT_FRAMES: Int = 200
const PONG_DEFAULT_SEED: Int = 5
const PONG_DEFAULT_CHECKPOINTS: String = "0,40,80,120,160,199"
const PONG_BG: Int = 0xFF101418

const PONG_KEY_W: Int = 87
const PONG_KEY_S: Int = 83
const PONG_KEY_R: Int = 82

struct PongGame {
    ball_x: Int,
    ball_y: Int,
    vx: Int,
    vy: Int,
    left_y: Int,
    right_y: Int,
    score_l: Int,
    score_r: Int,
    alive: Bool,
    winner: Int,
    tick: Int,
    rng: Int,
    gameovers: Int,
    goals: Int,
}

fn pong_clamp(v: Int, lo: Int, hi: Int) -> Int {
    if v < lo {
        return lo
    }
    if v > hi {
        return hi
    }
    v
}

// Place the ball at the center and pick a deterministic serve direction.
fn pong_serve(g: PongGame) -> PongGame {
    var ng = g
    ng.ball_x = (PONG_W - PONG_BALL) / 2
    ng.ball_y = (PONG_H - PONG_BALL) / 2
    ng.rng = game_rng_next(ng.rng)
    if ng.rng % 2 == 0 {
        ng.vx = PONG_BALL_SPEED
    } else {
        ng.vx = -PONG_BALL_SPEED
    }
    ng.rng = game_rng_next(ng.rng)
    ng.vy = (ng.rng % 5) - 2
    if ng.vy == 0 {
        ng.vy = 1
    }
    ng
}

fn pong_init(seed: Int) -> PongGame {
    let g = PongGame {
        ball_x: 0,
        ball_y: 0,
        vx: 0,
        vy: 0,
        left_y: (PONG_H - PONG_PADDLE_H) / 2,
        right_y: (PONG_H - PONG_PADDLE_H) / 2,
        score_l: 0,
        score_r: 0,
        alive: true,
        winner: 0,
        tick: 0,
        rng: (seed * 2654435761 + 12345) & 0x7FFFFFFF,
        gameovers: 0,
        goals: 0,
    }
    pong_serve(g)
}

fn pong_restart(g: PongGame) -> PongGame {
    var ng = g
    ng.left_y = (PONG_H - PONG_PADDLE_H) / 2
    ng.right_y = (PONG_H - PONG_PADDLE_H) / 2
    ng.score_l = 0
    ng.score_r = 0
    ng.alive = true
    ng.winner = 0
    ng.tick = 0
    pong_serve(ng)
}

fn pong_step(g: PongGame, input: InputState) -> PongGame {
    var ng = g
    if !ng.alive {
        if gfx_key_pressed(input, PONG_KEY_R) {
            return pong_restart(ng)
        }
        return ng
    }
    ng.tick += 1
    // Left paddle (player).
    let up = gfx_key_down(input, GFX_KEY_UP) || gfx_key_down(input, PONG_KEY_W)
    let down = gfx_key_down(input, GFX_KEY_DOWN) || gfx_key_down(input, PONG_KEY_S)
    if up && !down {
        ng.left_y = pong_clamp(ng.left_y - PONG_PADDLE_SPEED, 0, PONG_H - PONG_PADDLE_H)
    } else if down && !up {
        ng.left_y = pong_clamp(ng.left_y + PONG_PADDLE_SPEED, 0, PONG_H - PONG_PADDLE_H)
    }
    // Right paddle (AI): follow the ball center at limited speed.
    let ai_target = ng.ball_y + PONG_BALL / 2 - PONG_PADDLE_H / 2
    if ng.right_y < ai_target {
        ng.right_y = pong_clamp(ng.right_y + PONG_AI_SPEED, 0, PONG_H - PONG_PADDLE_H)
    } else if ng.right_y > ai_target {
        ng.right_y = pong_clamp(ng.right_y - PONG_AI_SPEED, 0, PONG_H - PONG_PADDLE_H)
    }
    // Move ball.
    ng.ball_x += ng.vx
    ng.ball_y += ng.vy
    if ng.ball_y < 0 {
        ng.ball_y = 0
        ng.vy = abs(ng.vy)
    }
    if ng.ball_y + PONG_BALL > PONG_H {
        ng.ball_y = PONG_H - PONG_BALL
        ng.vy = -abs(ng.vy)
    }
    // Left paddle collision.
    if ng.vx < 0 && ng.ball_x <= PONG_LEFT_X + PONG_PADDLE_W &&
        ng.ball_x + PONG_BALL >= PONG_LEFT_X && ng.ball_y + PONG_BALL >= ng.left_y &&
        ng.ball_y <= ng.left_y + PONG_PADDLE_H {
        ng.ball_x = PONG_LEFT_X + PONG_PADDLE_W
        ng.vx = abs(ng.vx)
        let rel = (ng.ball_y + PONG_BALL / 2) - (ng.left_y + PONG_PADDLE_H / 2)
        ng.vy = pong_clamp(rel / 6,-3, 3)
        if ng.vy == 0 {
            ng.vy = -1
        }
    }
    // Right paddle collision.
    if ng.vx > 0 && ng.ball_x + PONG_BALL >= PONG_RIGHT_X && ng.ball_x <= PONG_RIGHT_X + PONG_PADDLE_W &&
        ng.ball_y + PONG_BALL >= ng.right_y && ng.ball_y <= ng.right_y + PONG_PADDLE_H {
        ng.ball_x = PONG_RIGHT_X - PONG_BALL
        ng.vx = -abs(ng.vx)
        let rel = (ng.ball_y + PONG_BALL / 2) - (ng.right_y + PONG_PADDLE_H / 2)
        ng.vy = pong_clamp(rel / 6,-3, 3)
        if ng.vy == 0 {
            ng.vy = 1
        }
    }
    // Scoring: ball leaves the left or right edge.
    if ng.ball_x + PONG_BALL < 0 {
        ng.score_r += 1
        ng.goals += 1
        if ng.score_r >= PONG_WIN_SCORE {
            ng.alive = false
            ng.winner = 2
            ng.gameovers += 1
        } else {
            ng = pong_serve(ng)
        }
    } else if ng.ball_x > PONG_W {
        ng.score_l += 1
        ng.goals += 1
        if ng.score_l >= PONG_WIN_SCORE {
            ng.alive = false
            ng.winner = 1
            ng.gameovers += 1
        } else {
            ng = pong_serve(ng)
        }
    }
    ng
}

fn pong_scene(g: PongGame) -> Array<GfxCmd> {
    var cmds: Array<GfxCmd> = []
    // Center dashed line.
    var y = 4
    while y < PONG_H - 4 {
        cmds.push(gfx_fill_rect(PONG_W / 2 - 1, y, 2, 6, 0xFF303840))
        y += 12
    }
    // Scores and labels.
    cmds.push(gfx_text(16, 8, "PLAYER", 0xFF90A0B0, 1))
    cmds.push(gfx_text(280, 8, "CPU", 0xFF90A0B0, 1))
    cmds.push(gfx_text(126, 8, str(g.score_l), 0xFFFFFFFF, 2))
    cmds.push(gfx_text(174, 8, str(g.score_r), 0xFFFFFFFF, 2))
    // Paddles and ball.
    cmds.push(gfx_fill_rect(PONG_LEFT_X, g.left_y, PONG_PADDLE_W, PONG_PADDLE_H, 0xFF40E0FF))
    cmds.push(gfx_fill_rect(PONG_RIGHT_X, g.right_y, PONG_PADDLE_W, PONG_PADDLE_H, 0xFFFF7070))
    cmds.push(gfx_fill_rect(g.ball_x, g.ball_y, PONG_BALL, PONG_BALL, 0xFFFFE040))
    if !g.alive {
        cmds.push(gfx_fill_rect(40, 70, 240, 60, 0xFF181C20))
        cmds.push(gfx_draw_rect(40, 70, 240, 60, 0xFFE04040))
        if g.winner == 1 {
            cmds.push(gfx_text(72, 80, "PLAYER WINS", 0xFF60FF80, 2))
        } else {
            cmds.push(gfx_text(96, 80, "CPU WINS", 0xFFFF6060, 2))
        }
        cmds.push(gfx_text(88, 108, "PRESS R TO RESTART", 0xFFE0E0E0, 1))
    }
    cmds
}

fn pong_render(g: PongGame) -> Canvas {
    let noimg: Array<Image> = []
    gfx_render(PONG_W, PONG_H, PONG_BG, pong_scene(g), noimg)
}

const PONG_DEFAULT_SCRIPT: String = "frames 200\n" + "frame 10 keydown up\n" + "frame 22 keyup up\n" +
    "frame 40 keydown down\n" + "frame 70 keyup down\n" + "frame 90 keydown up\n" +
    "frame 130 keyup up\n"

const PONG_USAGE: String = "Hydrogen Pong -- gfx example\n" +
    "usage (Linux): hydrogen run examples/games/pong.hy --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h --link X11 --link asound -- [options]\n" +
    "usage (Windows): hydrogen build --target=x86_64-windows examples/games/pong.hy -o pong.exe --include stdlib/gfx/win32_min.h --link kernel32 --link user32 --link gdi32 --link winmm\n" +
    "  --headless             run without a window (default)\n" +
    "  --interactive          open a window (X11 on Linux, User32/GDI on Windows) (Up/Down or W/S, R restart, Esc quit)\n" +
    "  --frames N             headless frame count (default 200)\n" +
    "  --checkpoints SPEC     frames to render, e.g. 0,40,80 or all\n" +
    "  --out DIR              save checkpoint PNGs into DIR\n" +
    "  --script PATH          headless input script (see docs/GAME_DEV.md)\n" +
    "  --seed N               deterministic RNG seed (default 5)\n" +
    "  --fps N                interactive frame rate (default 30)\n" +
    "  --audio                enable generated SFX (ALSA on Linux, WinMM on Windows; default off)\n" +
    "  --audio-device NAME    audio device (default \"default\"; \"null\" = silent test sink)\n" +
    "  --help                 show this help\n"

fn pong_run_headless(args: GameArgs, script: InputScript) -> Int {
    let checkpoints = match gfx_parse_checkpoints(args.checkpoints, args.frames) {
        Result::Ok(v) => v,
        Result::Err(e) => {
            println("pong: {}", e)
            return 1
        }
    }
    var ga = match game_audio_setup(args) {
        Result::Ok(a) => a,
        Result::Err(e) => {
            println("pong: {}", e)
            return 1
        }
    }
    var sfx: Array<AudioClip> = []
    if args.audio {
        sfx = game_sfx_bank()
    }
    var g = pong_init(args.seed)
    var input = gfx_input_state_new()
    var f = 0
    while f < args.frames {
        input = gfx_input_apply_script(input, script, f)
        let before = g
        g = pong_step(g, input)
        if g.score_l > before.score_l {
            println("goal frame={} side=left score={}-{}", f, g.score_l, g.score_r)
            if args.audio {
                ga = game_audio_play(ga, GAME_SFX_PADDLE, 40)
            }
        }
        if g.score_r > before.score_r {
            println("goal frame={} side=right score={}-{}", f, g.score_l, g.score_r)
            if args.audio {
                ga = game_audio_play(ga, GAME_SFX_PADDLE,-40)
            }
        }
        if before.alive && !g.alive {
            let side = if g.winner == 1 { "left" } else { "right" }
            println("gameover frame={} winner={} score={}-{}", f, side, g.score_l, g.score_r)
            if args.audio {
                let clip = if g.winner == 1 { GAME_SFX_WIN } else { GAME_SFX_LOSE }
                ga = game_audio_play(ga, clip, 0)
            }
        }
        if !before.alive && g.alive {
            println("restart frame={} score={}-{}", f, g.score_l, g.score_r)
            if args.audio {
                ga = game_audio_play(ga, GAME_SFX_MOVE, 0)
            }
        }
        if args.audio {
            // Paddle bounce: serve direction is unchanged only when no goal
            // was scored this frame.
            let no_goal = g.score_l == before.score_l && g.score_r == before.score_r
            if g.alive == before.alive && no_goal && g.vx != before.vx {
                let pan = if g.ball_x < PONG_W / 2 {-50 } else { 50 }
                ga = game_audio_play(ga, GAME_SFX_PADDLE, pan)
            }
            ga = game_audio_pump(ga, sfx, game_audio_frames_per_tick(args))
            if ga.failed {
                let fin = game_audio_finish(ga)
                println("pong: {}", ga.error)
                return 1
            }
        }
        if gfx_in_checkpoints(checkpoints, f) {
            let canvas = pong_render(g)
            match game_emit_checkpoint(canvas, f, args.out_dir, "pong") {
                Result::Ok(_) => {}
                Result::Err(e) => {
                    println("pong: {}", e)
                    return 1
                }
            }
        }
        f += 1
    }
    println("final frame={} score={}-{} alive={} goals={} gameovers={}", args.frames - 1, g.score_l,
        g.score_r, g.alive, g.goals, g.gameovers)
    if args.audio {
        let fin = game_audio_finish(ga)
        if fin.len() > 0 {
            println("pong: {}", fin)
            return 1
        }
        println("{}", game_audio_summary(ga))
    }
    0
}

fn pong_run_interactive(args: GameArgs) -> Int {
    var ga = match game_audio_setup(args) {
        Result::Ok(a) => a,
        Result::Err(e) => {
            println("pong: {}", e)
            return 1
        }
    }
    var sfx: Array<AudioClip> = []
    if args.audio {
        sfx = game_sfx_bank()
    }
    match gfx_window_open("Hydrogen Pong", PONG_W, PONG_H) {
        Result::Ok(win) => {
            var g = pong_init(args.seed)
            var input = gfx_input_state_new()
            let noimg: Array<Image> = []
            let frame_ms = 1000 / args.fps
            var last_audio_ms = monotonic_ms()
            var running = true
            while running {
                let evs = gfx_window_poll(win)
                input = gfx_input_begin_frame(input)
                input = gfx_input_apply(input, evs)
                if input.quit || gfx_key_down(input, GFX_KEY_ESC) {
                    running = false
                } else {
                    let before = g
                    g = pong_step(g, input)
                    if args.audio {
                        if g.score_l > before.score_l {
                            ga = game_audio_play(ga, GAME_SFX_PADDLE, 40)
                        } else if g.score_r > before.score_r {
                            ga = game_audio_play(ga, GAME_SFX_PADDLE,-40)
                        } else if before.alive && !g.alive {
                            let clip = if g.winner == 1 { GAME_SFX_WIN } else { GAME_SFX_LOSE }
                            ga = game_audio_play(ga, clip, 0)
                        } else if !before.alive && g.alive {
                            ga = game_audio_play(ga, GAME_SFX_MOVE, 0)
                        } else if g.vx != before.vx {
                            let pan = if g.ball_x < PONG_W / 2 {-50 } else { 50 }
                            ga = game_audio_play(ga, GAME_SFX_PADDLE, pan)
                        }
                    }
                    gfx_window_present(win, PONG_BG, pong_scene(g), noimg)
                    if args.audio {
                        let now_ms = monotonic_ms()
                        let nframes = game_audio_frames_for_ms(now_ms - last_audio_ms)
                        last_audio_ms = now_ms
                        ga = game_audio_pump(ga, sfx, nframes)
                        if ga.failed {
                            running = false
                        }
                    }
                }
                sleep_ms(frame_ms)
            }
            gfx_window_close(win)
            if args.audio {
                let fin = game_audio_finish(ga)
                if fin.len() > 0 {
                    println("pong: {}", fin)
                    return 1
                }
            }
            0
        }
        Result::Err(e) => {
            if args.audio {
                let fin = game_audio_finish(ga)
            }
            println("pong: {}", e)
            1
        }
    }
}

fn main() -> Int {
    let argv = args()
    match game_parse_args(argv, PONG_DEFAULT_FRAMES, PONG_DEFAULT_CHECKPOINTS, PONG_DEFAULT_SEED,
        30) {
        Result::Err(e) => {
            println("pong: {}", e)
            1
        }
        Result::Ok(a) => {
            if a.help {
                println(PONG_USAGE)
                return 0
            }
            if a.interactive {
                return pong_run_interactive(a)
            }
            match game_load_script(a, PONG_DEFAULT_SCRIPT) {
                Result::Err(e) => {
                    println("pong: {}", e)
                    1
                }
                Result::Ok(script) => pong_run_headless(a, script),
            }
        }
    }
}
