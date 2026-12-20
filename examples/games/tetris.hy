// Hydrogen Tetris -- example 2D game for the gfx library.
//
// Run headless (deterministic, default):
//   ./build/hydrogen run examples/games/tetris.hy --include stdlib/gfx/x11_min.h --link X11 -- --frames 120
// Run with an X11 window on a desktop:
//   ./build/hydrogen run examples/games/tetris.hy --include stdlib/gfx/x11_min.h --link X11 -- --interactive
//
// Controls (interactive): Left/Right or A/D move, Up or W rotate, Down or S
// soft drop, R restart after game over, Esc quit.
import "../../stdlib/gfx/gfx.hy"
import "../../stdlib/gfx/backend.hy"
import "game_common.hy"

const TETRIS_COLS: Int = 10
const TETRIS_ROWS: Int = 20
const TETRIS_CELL: Int = 12
const TETRIS_FX: Int = 8
const TETRIS_FY: Int = 8
const TETRIS_W: Int = 228
const TETRIS_H: Int = 256
const TETRIS_PANEL_X: Int = 138
const TETRIS_DROP_FRAMES: Int = 6
const TETRIS_DEFAULT_FRAMES: Int = 120
const TETRIS_DEFAULT_SEED: Int = 3
const TETRIS_DEFAULT_CHECKPOINTS: String = "0,30,60,90,119"
const TETRIS_BG: Int = 0xFF101418

const TETRIS_KEY_A: Int = 65
const TETRIS_KEY_D: Int = 68
const TETRIS_KEY_S: Int = 83
const TETRIS_KEY_W: Int = 87
const TETRIS_KEY_R: Int = 82

// 7 tetrominoes (I O T S Z J L) x 4 rotations x 4 rows (4-bit rows, bit 3 =
// leftmost column).  Index: (kind * 4 + rot) * 4 + row.
const TETRIS_SHAPES: Array<Int> = [
    0x0, 0xF, 0x0, 0x0, 0x2, 0x2, 0x2, 0x2, 0x0, 0x0, 0xF, 0x0, 0x4, 0x4, 0x4, 0x4,
    0x6, 0x6, 0x0, 0x0, 0x0, 0x3, 0x3, 0x0, 0x0, 0x0, 0x6, 0x6, 0x0, 0xC, 0xC, 0x0,
    0x4, 0xE, 0x0, 0x0, 0x2, 0x3, 0x2, 0x0, 0x0, 0x0, 0x7, 0x2, 0x0, 0x4, 0xC, 0x4,
    0x6, 0xC, 0x0, 0x0, 0x2, 0x3, 0x1, 0x0, 0x0, 0x0, 0x3, 0x6, 0x0, 0x8, 0xC, 0x4,
    0xC, 0x6, 0x0, 0x0, 0x1, 0x3, 0x2, 0x0, 0x0, 0x0, 0x6, 0x3, 0x0, 0x4, 0xC, 0x8,
    0x8, 0xE, 0x0, 0x0, 0x3, 0x2, 0x2, 0x0, 0x0, 0x0, 0x7, 0x1, 0x0, 0x4, 0x4, 0xC,
    0x2, 0xE, 0x0, 0x0, 0x2, 0x2, 0x3, 0x0, 0x0, 0x0, 0x7, 0x4, 0x0, 0xC, 0x4, 0x4,
]

// Colors for board cells 1..7 (I O T S Z J L).
const TETRIS_COLORS: Array<Int> = [
    0x00000000,
    0xFF00E0E0,
    0xFFFFE040,
    0xFFB040FF,
    0xFF40E060,
    0xFFE04040,
    0xFF4060FF,
    0xFFFFA030,
]

struct TetrisGame {
    board: Array<Int>,
    kind: Int,
    rot: Int,
    px: Int,
    py: Int,
    next_kind: Int,
    score: Int,
    lines: Int,
    alive: Bool,
    tick: Int,
    rng: Int,
    gameovers: Int,
}

fn tetris_piece_cell(kind: Int, rot: Int, cx: Int, cy: Int) -> Bool {
    let row = TETRIS_SHAPES[ (kind * 4 + rot) * 4 + cy]
    ( (row >>(3 - cx)) & 1) == 1
}

fn tetris_collides(board: Array<Int>, kind: Int, rot: Int, px: Int, py: Int) -> Bool {
    var cy = 0
    while cy < 4 {
        var cx = 0
        while cx < 4 {
            if tetris_piece_cell(kind, rot, cx, cy) {
                let bx = px + cx
                let by = py + cy
                if bx < 0 || bx >= TETRIS_COLS || by >= TETRIS_ROWS {
                    return true
                }
                if by >= 0 && board[by * TETRIS_COLS + bx] != 0 {
                    return true
                }
            }
            cx += 1
        }
        cy += 1
    }
    false
}

// Spawn the next piece at the top; triggers game over when it cannot fit.
fn tetris_spawn(g: TetrisGame) -> TetrisGame {
    var ng = g
    ng.kind = ng.next_kind
    ng.rot = 0
    ng.px = 3
    ng.py = 0
    ng.rng = game_rng_next(ng.rng)
    ng.next_kind = ng.rng % 7
    if tetris_collides(ng.board, ng.kind, ng.rot, ng.px, ng.py) {
        ng.alive = false
        ng.gameovers += 1
    }
    ng
}

// Lock the current piece into the board, clear full lines, then spawn next.
fn tetris_lock(g: TetrisGame) -> TetrisGame {
    var ng = g
    var cy = 0
    while cy < 4 {
        var cx = 0
        while cx < 4 {
            if tetris_piece_cell(ng.kind, ng.rot, cx, cy) {
                let bx = ng.px + cx
                let by = ng.py + cy
                if bx >= 0 && bx < TETRIS_COLS && by >= 0 && by < TETRIS_ROWS {
                    ng.board[by * TETRIS_COLS + bx] = ng.kind + 1
                }
            }
            cx += 1
        }
        cy += 1
    }
    // Clear full rows by compacting non-full rows toward the bottom.
    var nb = filled_array(0, TETRIS_COLS * TETRIS_ROWS)
    var write_row = TETRIS_ROWS - 1
    var cleared = 0
    var r = TETRIS_ROWS - 1
    while r >= 0 {
        var full = true
        var x = 0
        while x < TETRIS_COLS {
            if ng.board[r * TETRIS_COLS + x] == 0 {
                full = false
            }
            x += 1
        }
        if full {
            cleared += 1
        } else if write_row >= 0 {
            var x2 = 0
            while x2 < TETRIS_COLS {
                nb[write_row * TETRIS_COLS + x2] = ng.board[r * TETRIS_COLS + x2]
                x2 += 1
            }
            write_row -= 1
        }
        r -= 1
    }
    ng.board = nb
    if cleared > 0 {
        let points = [0, 100, 300, 500, 800]
        ng.score += points[cleared]
        ng.lines += cleared
    }
    tetris_spawn(ng)
}

fn tetris_restart(g: TetrisGame) -> TetrisGame {
    var ng = g
    ng.board = filled_array(0, TETRIS_COLS * TETRIS_ROWS)
    ng.score = 0
    ng.lines = 0
    ng.tick = 0
    ng.alive = true
    ng.rot = 0
    ng.px = 3
    ng.py = 0
    tetris_spawn(ng)
}

fn tetris_init(seed: Int) -> TetrisGame {
    let g = TetrisGame {
        board: filled_array(0, TETRIS_COLS * TETRIS_ROWS),
        kind: 0,
        rot: 0,
        px: 3,
        py: 0,
        next_kind: ( (seed * 2654435761 + 12345) & 0x7FFFFFFF) % 7,
        score: 0,
        lines: 0,
        alive: true,
        tick: 0,
        rng: (seed * 2654435761 + 12345) & 0x7FFFFFFF,
        gameovers: 0,
    }
    tetris_spawn(g)
}

fn tetris_step(g: TetrisGame, input: InputState) -> TetrisGame {
    var ng = g
    if !ng.alive {
        if gfx_key_pressed(input, TETRIS_KEY_R) {
            return tetris_restart(ng)
        }
        return ng
    }
    ng.tick += 1
    // Horizontal movement.
    if gfx_key_pressed(input, GFX_KEY_LEFT) || gfx_key_pressed(input, TETRIS_KEY_A) {
        if !tetris_collides(ng.board, ng.kind, ng.rot, ng.px - 1, ng.py) {
            ng.px -= 1
        }
    }
    if gfx_key_pressed(input, GFX_KEY_RIGHT) || gfx_key_pressed(input, TETRIS_KEY_D) {
        if !tetris_collides(ng.board, ng.kind, ng.rot, ng.px + 1, ng.py) {
            ng.px += 1
        }
    }
    // Rotation (clockwise).
    if gfx_key_pressed(input, GFX_KEY_UP) || gfx_key_pressed(input, TETRIS_KEY_W) {
        let nr = (ng.rot + 1) % 4
        if !tetris_collides(ng.board, ng.kind, nr, ng.px, ng.py) {
            ng.rot = nr
        }
    }
    // Soft drop.
    var locked = false
    if gfx_key_pressed(input, GFX_KEY_DOWN) || gfx_key_pressed(input, TETRIS_KEY_S) {
        if !tetris_collides(ng.board, ng.kind, ng.rot, ng.px, ng.py + 1) {
            ng.py += 1
            ng.score += 1
        } else {
            ng = tetris_lock(ng)
            locked = true
        }
    }
    // Gravity.
    if !locked && ng.tick % TETRIS_DROP_FRAMES == 0 {
        if !tetris_collides(ng.board, ng.kind, ng.rot, ng.px, ng.py + 1) {
            ng.py += 1
        } else {
            ng = tetris_lock(ng)
        }
    }
    ng
}

fn tetris_scene(g: TetrisGame) -> Array<GfxCmd> {
    var cmds: Array<GfxCmd> = []
    // Playfield frame and background.
    cmds.push(gfx_fill_rect(TETRIS_FX, TETRIS_FY, TETRIS_COLS * TETRIS_CELL,
        TETRIS_ROWS * TETRIS_CELL, 0xFF181C22))
    cmds.push(gfx_draw_rect(TETRIS_FX - 1, TETRIS_FY - 1, TETRIS_COLS * TETRIS_CELL + 2,
        TETRIS_ROWS * TETRIS_CELL + 2, 0xFF506070))
    var y = 0
    while y < TETRIS_ROWS {
        var x = 0
        while x < TETRIS_COLS {
            let v = g.board[y * TETRIS_COLS + x]
            if v > 0 {
                cmds.push(gfx_fill_rect(
                    TETRIS_FX + x * TETRIS_CELL + 1, TETRIS_FY + y * TETRIS_CELL + 1,
                    TETRIS_CELL - 2, TETRIS_CELL - 2, TETRIS_COLORS[v],
                ))
            }
            x += 1
        }
        y += 1
    }
    if g.alive {
        var cy = 0
        while cy < 4 {
            var cx = 0
            while cx < 4 {
                if tetris_piece_cell(g.kind, g.rot, cx, cy) {
                    let by = g.py + cy
                    if by >= 0 && by < TETRIS_ROWS {
                        let bx = g.px + cx
                        cmds.push(gfx_fill_rect(
                            TETRIS_FX + bx * TETRIS_CELL + 1, TETRIS_FY + by * TETRIS_CELL + 1,
                            TETRIS_CELL - 2, TETRIS_CELL - 2, TETRIS_COLORS[g.kind + 1],
                        ))
                    }
                }
                cx += 1
            }
            cy += 1
        }
    }
    // Side panel.
    let panel = TETRIS_PANEL_X
    cmds.push(gfx_text(panel, 12, "SCORE", 0xFFA0B0C0, 1))
    cmds.push(gfx_text(panel, 26, str(g.score), 0xFFFFFFFF, 1))
    cmds.push(gfx_text(panel, 46, "LINES", 0xFFA0B0C0, 1))
    cmds.push(gfx_text(panel, 60, str(g.lines), 0xFFFFFFFF, 1))
    cmds.push(gfx_text(panel, 84, "NEXT", 0xFFA0B0C0, 1))
    var ncy = 0
    while ncy < 4 {
        var ncx = 0
        while ncx < 4 {
            if tetris_piece_cell(g.next_kind, 0, ncx, ncy) {
                cmds.push(gfx_fill_rect(panel + 4 + ncx * 8, 98 + ncy * 8, 7, 7,
                    TETRIS_COLORS[g.next_kind + 1]))
            }
            ncx += 1
        }
        ncy += 1
    }
    cmds.push(gfx_text(panel, 142, "LEFT/RIGHT", 0xFF808890, 1))
    cmds.push(gfx_text(panel, 154, "UP ROTATE", 0xFF808890, 1))
    cmds.push(gfx_text(panel, 166, "DOWN DROP", 0xFF808890, 1))
    cmds.push(gfx_text(panel, 178, "R RESTART", 0xFF808890, 1))
    cmds.push(gfx_text(panel, 190, "ESC QUIT", 0xFF808890, 1))
    if !g.alive {
        cmds.push(gfx_fill_rect(10, 96, TETRIS_W - 20, 64, 0xFF181C20))
        cmds.push(gfx_draw_rect(10, 96, TETRIS_W - 20, 64, 0xFFE04040))
        cmds.push(gfx_text(42, 106, "GAME OVER", 0xFFFF6060, 2))
        cmds.push(gfx_text(82, 134, "PRESS R", 0xFFE0E0E0, 1))
    }
    cmds
}

fn tetris_render(g: TetrisGame) -> Canvas {
    let noimg: Array<Image> = []
    gfx_render(TETRIS_W, TETRIS_H, TETRIS_BG, tetris_scene(g), noimg)
}

const TETRIS_DEFAULT_SCRIPT: String = "frames 120\n" + "frame 4 keydown left\n" +
    "frame 6 keyup left\n" + "frame 12 keydown up\n" + "frame 14 keyup up\n" +
    "frame 20 keydown right\n" + "frame 22 keyup right\n" + "frame 28 keydown right\n" +
    "frame 30 keyup right\n" + "frame 36 keydown down\n" + "frame 40 keydown down\n" +
    "frame 44 keydown down\n" + "frame 48 keydown down\n" + "frame 52 keydown down\n" +
    "frame 58 keydown up\n" + "frame 60 keyup up\n" + "frame 70 keydown left\n" +
    "frame 72 keyup left\n" + "frame 80 keydown down\n" + "frame 84 keydown down\n" +
    "frame 88 keydown down\n" + "frame 92 keydown down\n" + "frame 96 keydown down\n"

const TETRIS_USAGE: String = "Hydrogen Tetris -- gfx example\n" +
    "usage (Linux): hydrogen run examples/games/tetris.hy --include stdlib/gfx/x11_min.h --include stdlib/gfx/alsa_min.h --link X11 --link asound -- [options]\n" +
    "usage (Windows): hydrogen build --target=x86_64-windows examples/games/tetris.hy -o tetris.exe --include stdlib/gfx/win32_min.h --link kernel32 --link user32 --link gdi32 --link winmm\n" +
    "  --headless             run without a window (default)\n" +
    "  --interactive          open a window (X11 on Linux, User32/GDI on Windows) (arrows/WASD, R restart, Esc quit)\n" +
    "  --frames N             headless frame count (default 120)\n" +
    "  --checkpoints SPEC     frames to render, e.g. 0,30,60 or all\n" +
    "  --out DIR              save checkpoint PNGs into DIR\n" +
    "  --script PATH          headless input script (see docs/GAME_DEV.md)\n" +
    "  --seed N               deterministic RNG seed (default 3)\n" +
    "  --fps N                interactive frame rate (default 30)\n" +
    "  --audio                enable generated SFX (ALSA on Linux, WinMM on Windows; default off)\n" +
    "  --audio-device NAME    audio device (default \"default\"; \"null\" = silent test sink)\n" +
    "  --help                 show this help\n"

fn tetris_run_headless(args: GameArgs, script: InputScript) -> Int {
    let checkpoints = match gfx_parse_checkpoints(args.checkpoints, args.frames) {
        Result::Ok(v) => v,
        Result::Err(e) => {
            println("tetris: {}", e)
            return 1
        }
    }
    var ga = match game_audio_setup(args) {
        Result::Ok(a) => a,
        Result::Err(e) => {
            println("tetris: {}", e)
            return 1
        }
    }
    var sfx: Array<AudioClip> = []
    if args.audio {
        sfx = game_sfx_bank()
    }
    var g = tetris_init(args.seed)
    var input = gfx_input_state_new()
    var f = 0
    while f < args.frames {
        input = gfx_input_apply_script(input, script, f)
        let before = g
        g = tetris_step(g, input)
        if before.alive && !g.alive {
            println("gameover frame={} score={} lines={}", f, g.score, g.lines)
            if args.audio {
                ga = game_audio_play(ga, GAME_SFX_OVER, 0)
            }
        }
        if !before.alive && g.alive {
            println("restart frame={} score={}", f, g.score)
            if args.audio {
                ga = game_audio_play(ga, GAME_SFX_MOVE, 0)
            }
        }
        if args.audio {
            if g.lines > before.lines {
                ga = game_audio_play(ga, GAME_SFX_CLEAR, 0)
            } else if g.score > before.score && g.alive == before.alive {
                ga = game_audio_play(ga, GAME_SFX_MOVE, 0)
            } else if before.alive && g.alive && (g.rot != before.rot || g.px != before.px) {
                ga = game_audio_play(ga, GAME_SFX_MOVE,-20)
            }
            ga = game_audio_pump(ga, sfx, game_audio_frames_per_tick(args))
            if ga.failed {
                let fin = game_audio_finish(ga)
                println("tetris: {}", ga.error)
                return 1
            }
        }
        if gfx_in_checkpoints(checkpoints, f) {
            let canvas = tetris_render(g)
            match game_emit_checkpoint(canvas, f, args.out_dir, "tetris") {
                Result::Ok(_) => {}
                Result::Err(e) => {
                    println("tetris: {}", e)
                    return 1
                }
            }
        }
        f += 1
    }
    println("final frame={} score={} lines={} alive={} gameovers={}", args.frames - 1, g.score,
        g.lines, g.alive, g.gameovers)
    if args.audio {
        let fin = game_audio_finish(ga)
        if fin.len() > 0 {
            println("tetris: {}", fin)
            return 1
        }
        println("{}", game_audio_summary(ga))
    }
    0
}

fn tetris_run_interactive(args: GameArgs) -> Int {
    var ga = match game_audio_setup(args) {
        Result::Ok(a) => a,
        Result::Err(e) => {
            println("tetris: {}", e)
            return 1
        }
    }
    var sfx: Array<AudioClip> = []
    if args.audio {
        sfx = game_sfx_bank()
    }
    match gfx_window_open("Hydrogen Tetris", TETRIS_W, TETRIS_H) {
        Result::Ok(win) => {
            var g = tetris_init(args.seed)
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
                    g = tetris_step(g, input)
                    if args.audio {
                        if before.alive && !g.alive {
                            ga = game_audio_play(ga, GAME_SFX_OVER, 0)
                        } else if !before.alive && g.alive {
                            ga = game_audio_play(ga, GAME_SFX_MOVE, 0)
                        } else if g.lines > before.lines {
                            ga = game_audio_play(ga, GAME_SFX_CLEAR, 0)
                        } else if g.score > before.score || g.rot != before.rot || g.px != before.px {
                            ga = game_audio_play(ga, GAME_SFX_MOVE,-20)
                        }
                    }
                    gfx_window_present(win, TETRIS_BG, tetris_scene(g), noimg)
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
                    println("tetris: {}", fin)
                    return 1
                }
            }
            0
        }
        Result::Err(e) => {
            if args.audio {
                let fin = game_audio_finish(ga)
            }
            println("tetris: {}", e)
            1
        }
    }
}

fn main() -> Int {
    let argv = args()
    match game_parse_args(argv, TETRIS_DEFAULT_FRAMES, TETRIS_DEFAULT_CHECKPOINTS,
        TETRIS_DEFAULT_SEED, 30) {
        Result::Err(e) => {
            println("tetris: {}", e)
            1
        }
        Result::Ok(a) => {
            if a.help {
                println(TETRIS_USAGE)
                return 0
            }
            if a.interactive {
                return tetris_run_interactive(a)
            }
            match game_load_script(a, TETRIS_DEFAULT_SCRIPT) {
                Result::Err(e) => {
                    println("tetris: {}", e)
                    1
                }
                Result::Ok(script) => tetris_run_headless(a, script),
            }
        }
    }
}
