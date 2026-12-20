// Hydrogen Snake -- example 2D game for the gfx library.
//
// Run headless (deterministic, default):
//   ./build/hydrogen run examples/games/snake.hy --include stdlib/gfx/x11_min.h --link X11 -- --frames 90
// Run with an X11 window on a desktop:
//   ./build/hydrogen run examples/games/snake.hy --include stdlib/gfx/x11_min.h --link X11 -- --interactive
// Headless options: --frames N --checkpoints "0,15,30" --out DIR --script file --seed N
//
// Controls (interactive): arrow keys / WASD to steer, R to restart after game
// over, Esc to quit.  Headless input scripts use the same key names.
import "../../stdlib/gfx/gfx.hy"
import "../../stdlib/gfx/backend.hy"
import "game_common.hy"

const SNAKE_COLS: Int = 24
const SNAKE_ROWS: Int = 16
const SNAKE_CELL: Int = 12
const SNAKE_HUD_H: Int = 16
const SNAKE_W: Int = 288
const SNAKE_H: Int = 208
const SNAKE_STEP_FRAMES: Int = 3
const SNAKE_DEFAULT_FRAMES: Int = 90
const SNAKE_DEFAULT_SEED: Int = 7
const SNAKE_DEFAULT_CHECKPOINTS: String = "0,15,30,45,60,75,89"

const SNAKE_KEY_W: Int = 87
const SNAKE_KEY_A: Int = 65
const SNAKE_KEY_S: Int = 83
const SNAKE_KEY_D: Int = 68
const SNAKE_KEY_R: Int = 82

const SNAKE_BG: Int = 0xFF101418

struct SnakePt {
    x: Int,
    y: Int,
}

struct SnakeGame {
    snake: Array<SnakePt>,
    dir: Int,
    pending: Int,
    food_x: Int,
    food_y: Int,
    score: Int,
    alive: Bool,
    tick: Int,
    rng: Int,
    gameovers: Int,
    eaten: Int,
}

fn snake_dir_dx(dir: Int) -> Int {
    if dir == 1 {
        return 1
    }
    if dir == 3 {
        return -1
    }
    0
}

fn snake_dir_dy(dir: Int) -> Int {
    if dir == 0 {
        return -1
    }
    if dir == 2 {
        return 1
    }
    0
}

// Pick a new food cell deterministically from the RNG state, avoiding the snake.
fn snake_place_food(g: SnakeGame) -> SnakeGame {
    var ng = g
    let cells = SNAKE_COLS * SNAKE_ROWS
    var tries = 0
    loop {
        ng.rng = game_rng_next(ng.rng)
        let idx = ng.rng % cells
        let fx = idx % SNAKE_COLS
        let fy = idx / SNAKE_COLS
        var occupied = false
        for p in ng.snake {
            if p.x == fx && p.y == fy {
                occupied = true
            }
        }
        if !occupied || tries > 200 {
            ng.food_x = fx
            ng.food_y = fy
            break
        }
        tries += 1
    }
    ng
}

fn snake_init(seed: Int) -> SnakeGame {
    let cx = SNAKE_COLS / 2
    let cy = SNAKE_ROWS / 2
    var body: Array<SnakePt> = []
    body.push(SnakePt { x: cx, y: cy })
    body.push(SnakePt { x: cx - 1, y: cy })
    body.push(SnakePt { x: cx - 2, y: cy })
    let g = SnakeGame {
        snake: body,
        dir: 1,
        pending: 1,
        food_x: 0,
        food_y: 0,
        score: 0,
        alive: true,
        tick: 0,
        rng: (seed * 2654435761 + 12345) & 0x7FFFFFFF,
        gameovers: 0,
        eaten: 0,
    }
    snake_place_food(g)
}

// Restart after game over: fresh snake and food, keep RNG stream and count.
fn snake_restart(g: SnakeGame) -> SnakeGame {
    let cx = SNAKE_COLS / 2
    let cy = SNAKE_ROWS / 2
    var body: Array<SnakePt> = []
    body.push(SnakePt { x: cx, y: cy })
    body.push(SnakePt { x: cx - 1, y: cy })
    body.push(SnakePt { x: cx - 2, y: cy })
    var ng = g
    ng.snake = body
    ng.dir = 1
    ng.pending = 1
    ng.score = 0
    ng.alive = true
    ng.tick = 0
    ng.eaten = 0
    snake_place_food(ng)
}

fn snake_steer(input: InputState, g: SnakeGame) -> SnakeGame {
    var ng = g
    var want = ng.pending
    if gfx_key_pressed(input, GFX_KEY_UP) || gfx_key_pressed(input, SNAKE_KEY_W) {
        want = 0
    } else if gfx_key_pressed(input, GFX_KEY_RIGHT) || gfx_key_pressed(input, SNAKE_KEY_D) {
        want = 1
    } else if gfx_key_pressed(input, GFX_KEY_DOWN) || gfx_key_pressed(input, SNAKE_KEY_S) {
        want = 2
    } else if gfx_key_pressed(input, GFX_KEY_LEFT) || gfx_key_pressed(input, SNAKE_KEY_A) {
        want = 3
    }
    // Reject reversing onto the neck, considering the direction already queued.
    if want != ng.pending && (want + 2) % 4 != ng.pending {
        ng.pending = want
    }
    ng
}

// Advance one game frame: steering, movement every SNAKE_STEP_FRAMES, eating,
// wall/self collision and restart on R.
fn snake_step(g: SnakeGame, input: InputState) -> SnakeGame {
    var ng = g
    ng.tick += 1
    if !ng.alive {
        if gfx_key_pressed(input, SNAKE_KEY_R) {
            return snake_restart(ng)
        }
        return ng
    }
    ng = snake_steer(input, ng)
    if ng.tick % SNAKE_STEP_FRAMES != 0 {
        return ng
    }
    ng.dir = ng.pending
    let head = ng.snake[0]
    let nx = head.x + snake_dir_dx(ng.dir)
    let ny = head.y + snake_dir_dy(ng.dir)
    if nx < 0 || ny < 0 || nx >= SNAKE_COLS || ny >= SNAKE_ROWS {
        ng.alive = false
        ng.gameovers += 1
        return ng
    }
    let eats = nx == ng.food_x && ny == ng.food_y
    let body_len = ng.snake.len()
    var limit = body_len - 1
    if eats {
        limit = body_len
    }
    var hit = false
    var k = 0
    while k < limit {
        let seg = ng.snake[k]
        if seg.x == nx && seg.y == ny {
            hit = true
        }
        k += 1
    }
    if hit {
        ng.alive = false
        ng.gameovers += 1
        return ng
    }
    ng.snake.insert(0, SnakePt { x: nx, y: ny })
    if eats {
        ng.score += 10
        ng.eaten += 1
        ng = snake_place_food(ng)
    } else {
        let dropped = ng.snake.pop()
    }
    ng
}

// Build the draw-command list for the current game state.
fn snake_scene(g: SnakeGame) -> Array<GfxCmd> {
    var cmds: Array<GfxCmd> = []
    // HUD
    cmds.push(gfx_text(4, 3, "SCORE " + str(g.score), 0xFFE0E0E0, 1))
    cmds.push(gfx_text(180, 3, "LEN " + str(g.snake.len()), 0xFFA0A0A0, 1))
    // Playfield
    cmds.push(gfx_draw_rect(0, SNAKE_HUD_H, SNAKE_W, SNAKE_H - SNAKE_HUD_H, 0xFF404850))
    let fy = SNAKE_HUD_H + g.food_y * SNAKE_CELL
    cmds.push(gfx_fill_rect(g.food_x * SNAKE_CELL + 2, fy + 2, 8, 8, 0xFFE04040))
    cmds.push(gfx_fill_rect(g.food_x * SNAKE_CELL + 4, fy + 4, 4, 4, 0xFFFF9090))
    let oy = SNAKE_HUD_H
    var i = 0
    while i < g.snake.len() {
        let p = g.snake[i]
        let color = if i == 0 { 0xFFFFE040 } else { 0xFF40C060 }
        cmds.push(gfx_fill_rect(
            p.x * SNAKE_CELL + 1, oy + p.y * SNAKE_CELL + 1, SNAKE_CELL - 2, SNAKE_CELL - 2, color,
        ))
        i += 1
    }
    if !g.alive {
        cmds.push(gfx_fill_rect(36, 76, 216, 64, 0xFF181C20))
        cmds.push(gfx_draw_rect(36, 76, 216, 64, 0xFFE04040))
        cmds.push(gfx_text(78, 86, "GAME OVER", 0xFFFF6060, 2))
        cmds.push(gfx_text(84, 112, "PRESS R TO RESTART", 0xFFE0E0E0, 1))
    }
    cmds
}

fn snake_render(g: SnakeGame) -> Canvas {
    let noimg: Array<Image> = []
    gfx_render(SNAKE_W, SNAKE_H, SNAKE_BG, snake_scene(g), noimg)
}

const SNAKE_DEFAULT_SCRIPT: String = "frames 90\n" + "frame 6 keydown up\n" + "frame 8 keyup up\n" +
    "frame 24 keydown left\n" + "frame 26 keyup left\n" + "frame 44 keydown down\n" +
    "frame 46 keyup down\n" + "frame 62 keydown right\n" + "frame 64 keyup right\n"

const SNAKE_USAGE: String = "Hydrogen Snake -- gfx example\n" +
    "usage (Linux): hydrogen run examples/games/snake.hy --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h --link X11 --link asound -- [options]\n" +
    "usage (Windows): hydrogen build --target=x86_64-windows examples/games/snake.hy -o snake.exe --include stdlib/gfx/win32_min.h --link kernel32 --link user32 --link gdi32 --link winmm\n" +
    "  --headless             run without a window (default)\n" +
    "  --interactive          open a window (X11 on Linux, User32/GDI on Windows) (arrows/WASD, R restart, Esc quit)\n" +
    "  --frames N             headless frame count (default 90)\n" +
    "  --checkpoints SPEC     frames to render, e.g. 0,15,30 or all (default 0,15,...,89)\n" +
    "  --out DIR              save checkpoint PNGs into DIR\n" +
    "  --script PATH          headless input script (see docs/GAME_DEV.md)\n" +
    "  --seed N               deterministic RNG seed (default 7)\n" +
    "  --fps N                interactive frame rate (default 30)\n" +
    "  --audio                enable generated SFX (ALSA on Linux, WinMM on Windows; default off)\n" +
    "  --audio-device NAME    audio device (default \"default\"; \"null\" = silent test sink)\n" +
    "  --help                 show this help\n"

fn snake_run_headless(args: GameArgs, script: InputScript) -> Int {
    let checkpoints = match gfx_parse_checkpoints(args.checkpoints, args.frames) {
        Result::Ok(v) => v,
        Result::Err(e) => {
            println("snake: {}", e)
            return 1
        }
    }
    var ga = match game_audio_setup(args) {
        Result::Ok(a) => a,
        Result::Err(e) => {
            println("snake: {}", e)
            return 1
        }
    }
    var sfx: Array<AudioClip> = []
    if args.audio {
        sfx = game_sfx_bank()
    }
    var g = snake_init(args.seed)
    var input = gfx_input_state_new()
    var f = 0
    while f < args.frames {
        input = gfx_input_apply_script(input, script, f)
        let before = g
        g = snake_step(g, input)
        if before.alive && !g.alive {
            println("gameover frame={} score={}", f, g.score)
            if args.audio {
                ga = game_audio_play(ga, GAME_SFX_LOSE, 0)
            }
        }
        if !before.alive && g.alive {
            println("restart frame={} score={}", f, g.score)
            if args.audio {
                ga = game_audio_play(ga, GAME_SFX_MOVE, 0)
            }
        }
        if g.eaten > before.eaten {
            if args.audio {
                ga = game_audio_play(ga, GAME_SFX_EAT, 0)
            }
        }
        if args.audio {
            ga = game_audio_pump(ga, sfx, game_audio_frames_per_tick(args))
            if ga.failed {
                let fin = game_audio_finish(ga)
                println("snake: {}", ga.error)
                return 1
            }
        }
        if gfx_in_checkpoints(checkpoints, f) {
            let canvas = snake_render(g)
            match game_emit_checkpoint(canvas, f, args.out_dir, "snake") {
                Result::Ok(_) => {}
                Result::Err(e) => {
                    println("snake: {}", e)
                    return 1
                }
            }
        }
        f += 1
    }
    println("final frame={} score={} alive={} eaten={} gameovers={}", args.frames - 1, g.score,
        g.alive, g.eaten, g.gameovers)
    if args.audio {
        let fin = game_audio_finish(ga)
        if fin.len() > 0 {
            println("snake: {}", fin)
            return 1
        }
        println("{}", game_audio_summary(ga))
    }
    0
}

fn snake_run_interactive(args: GameArgs) -> Int {
    var ga = match game_audio_setup(args) {
        Result::Ok(a) => a,
        Result::Err(e) => {
            println("snake: {}", e)
            return 1
        }
    }
    var sfx: Array<AudioClip> = []
    if args.audio {
        sfx = game_sfx_bank()
    }
    match gfx_window_open("Hydrogen Snake", SNAKE_W, SNAKE_H) {
        Result::Ok(win) => {
            var g = snake_init(args.seed)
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
                    g = snake_step(g, input)
                    if args.audio {
                        if before.alive && !g.alive {
                            ga = game_audio_play(ga, GAME_SFX_LOSE, 0)
                        }
                        if !before.alive && g.alive {
                            ga = game_audio_play(ga, GAME_SFX_MOVE, 0)
                        }
                        if g.eaten > before.eaten {
                            ga = game_audio_play(ga, GAME_SFX_EAT, 0)
                        }
                    }
                    gfx_window_present(win, SNAKE_BG, snake_scene(g), noimg)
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
                    println("snake: {}", fin)
                    return 1
                }
            }
            0
        }
        Result::Err(e) => {
            if args.audio {
                let fin = game_audio_finish(ga)
            }
            println("snake: {}", e)
            1
        }
    }
}

fn main() -> Int {
    let argv = args()
    match game_parse_args(argv, SNAKE_DEFAULT_FRAMES, SNAKE_DEFAULT_CHECKPOINTS,
        SNAKE_DEFAULT_SEED, 30) {
        Result::Err(e) => {
            println("snake: {}", e)
            1
        }
        Result::Ok(a) => {
            if a.help {
                println(SNAKE_USAGE)
                return 0
            }
            if a.interactive {
                return snake_run_interactive(a)
            }
            match game_load_script(a, SNAKE_DEFAULT_SCRIPT) {
                Result::Err(e) => {
                    println("snake: {}", e)
                    1
                }
                Result::Ok(script) => snake_run_headless(a, script),
            }
        }
    }
}
