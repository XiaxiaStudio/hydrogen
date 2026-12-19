// Deterministic input state + scripted headless input for the Hydrogen gfx library.
//
// Logical keys are Ints:
//   * printable ASCII codes (e.g. 27 Esc, 32 Space, 65 'A', 97 'a', 13 Enter)
//   * named special keys starting at 1000: up/down/left/right/shift/ctrl/alt/home/end/pgup/pgdn
// `GFX_KEY_*` constants below name the common ones.  The same state is fed by
// the X11 backend (x11.hy) or by a headless input script.
//
// Input script format (plain text, one event per line, `#` comments):
//   frames 60                       (optional: nominal number of frames)
//   frame 5 keydown right           (key names or numeric codes)
//   frame 30 keyup right
//   frame 10 mousemove 120 80
//   frame 11 mousedown 1            (1 = left, 2 = middle, 3 = right)
//   frame 12 mouseup 1
//   frame 20 wheel -1
//   frame 40 quit
// Events of frame N are injected at the start of frame N (0-based frames).
// Key names: up down left right enter return esc escape space tab backspace
// shift ctrl control alt home end pgup pgdn, a single printable character
// (e.g. `a`, `R`, `+`), or an integer logical key code.
//
// Frame model: gfx_input_begin_frame clears one-frame edge state (pressed,
// released, chars, wheel); gfx_input_apply applies events to the current
// frame; gfx_input_apply_script does both for a scripted frame.
import "bytes.hy"

const GFX_KEY_BACKSPACE: Int = 8
const GFX_KEY_TAB: Int = 9
const GFX_KEY_ENTER: Int = 13
const GFX_KEY_ESC: Int = 27
const GFX_KEY_SPACE: Int = 32

const GFX_KEY_LEFT: Int = 1000
const GFX_KEY_RIGHT: Int = 1001
const GFX_KEY_UP: Int = 1002
const GFX_KEY_DOWN: Int = 1003
const GFX_KEY_SHIFT: Int = 1004
const GFX_KEY_CTRL: Int = 1005
const GFX_KEY_ALT: Int = 1006
const GFX_KEY_HOME: Int = 1007
const GFX_KEY_END: Int = 1008
const GFX_KEY_PGUP: Int = 1009
const GFX_KEY_PGDN: Int = 1010
const GFX_KEY_LIMIT: Int = 1100

enum InputEvent {
    KeyDown(Int),
    KeyUp(Int),
    MouseMove(Int, Int),
    MouseDown(Int),
    MouseUp(Int),
    Wheel(Int),
    Quit,
}

struct InputState {
    held: Array<Bool>,
    pressed: Array<Int>,
    released: Array<Int>,
    chars: Array<Int>,
    buttons: Array<Bool>,
    mouse_pressed: Array<Int>,
    mouse_released: Array<Int>,
    mouse_x: Int,
    mouse_y: Int,
    wheel: Int,
    quit: Bool,
}

struct InputScript {
    frames: Array<Int>,
    frame_events: Array<Array<InputEvent>>,
    horizon: Int,
}

fn gfx_input_state_new() -> InputState {
    InputState {
        held: filled_array(false, GFX_KEY_LIMIT),
        pressed: [],
        released: [],
        chars: [],
        buttons: filled_array(false, 8),
        mouse_pressed: [],
        mouse_released: [],
        mouse_x: 0,
        mouse_y: 0,
        wheel: 0,
        quit: false,
    }
}

// Clear per-frame edge state at the start of a new frame (held keys, mouse
// position/buttons and quit persist).
fn gfx_input_begin_frame(state: InputState) -> InputState {
    var s = state
    s.pressed = []
    s.released = []
    s.chars = []
    s.mouse_pressed = []
    s.mouse_released = []
    s.wheel = 0
    s
}

fn gfx_key_valid(key: Int) -> Bool {
    key >= 0 && key < GFX_KEY_LIMIT
}

// Apply a list of events to the state (does not clear previous edge state).
fn gfx_input_apply(state: InputState, events: Array<InputEvent>) -> InputState {
    var s = state
    for ev in events {
        match ev {
            InputEvent::KeyDown(key) => {
                if gfx_key_valid(key) && !s.held[key] {
                    s.held[key] = true
                    s.pressed.push(key)
                    if key >= 32 && key <= 126 {
                        s.chars.push(key)
                    }
                }
            }
            InputEvent::KeyUp(key) => {
                if gfx_key_valid(key) && s.held[key] {
                    s.held[key] = false
                    s.released.push(key)
                }
            }
            InputEvent::MouseMove(mx, my) => {
                s.mouse_x = mx
                s.mouse_y = my
            }
            InputEvent::MouseDown(button) => {
                if button >= 0 && button < 8 && !s.buttons[button] {
                    s.buttons[button] = true
                    s.mouse_pressed.push(button)
                }
            }
            InputEvent::MouseUp(button) => {
                if button >= 0 && button < 8 && s.buttons[button] {
                    s.buttons[button] = false
                    s.mouse_released.push(button)
                }
            }
            InputEvent::Wheel(delta) => {
                s.wheel += delta
            }
            InputEvent::Quit => {
                s.quit = true
            }
        }
    }
    s
}

// True while `key` is held.
fn gfx_key_down(state: InputState, key: Int) -> Bool {
    if !gfx_key_valid(key) {
        return false
    }
    state.held[key]
}

// True only on the frame `key` went from up to down.
fn gfx_key_pressed(state: InputState, key: Int) -> Bool {
    for k in state.pressed {
        if k == key {
            return true
        }
    }
    false
}

// True only on the frame `key` was released.
fn gfx_key_released(state: InputState, key: Int) -> Bool {
    for k in state.released {
        if k == key {
            return true
        }
    }
    false
}

fn gfx_mouse_down(state: InputState, button: Int) -> Bool {
    if button < 0 || button >= 8 {
        return false
    }
    state.buttons[button]
}

fn gfx_mouse_pressed(state: InputState, button: Int) -> Bool {
    for b in state.mouse_pressed {
        if b == button {
            return true
        }
    }
    false
}

fn gfx_mouse_released(state: InputState, button: Int) -> Bool {
    for b in state.mouse_released {
        if b == button {
            return true
        }
    }
    false
}

// True when a printable ASCII key went down this frame.
fn gfx_input_has_char(state: InputState) -> Bool {
    state.chars.len() > 0
}

// ---------------------------------------------------------------------------
// Script parsing
// ---------------------------------------------------------------------------

fn gfx_input_split_ws(line: String) -> Array<String> {
    var out: Array<String> = []
    var i = 0
    let n = line.len()
    while i < n {
        let b = gfx_byte_value(line[i])
        if b == 32 || b == 9 || b == 13 {
            i += 1
        } else {
            let start = i
            while i < n {
                let c = gfx_byte_value(line[i])
                if c == 32 || c == 9 || c == 13 {
                    break
                }
                i += 1
            }
            out.push(line.slice(start, i))
        }
    }
    out
}

fn gfx_input_key_name(tok: String) -> Int {
    let low = tok.to_lower()
    if low == "up" {
        return GFX_KEY_UP
    }
    if low == "down" {
        return GFX_KEY_DOWN
    }
    if low == "left" {
        return GFX_KEY_LEFT
    }
    if low == "right" {
        return GFX_KEY_RIGHT
    }
    if low == "enter" || low == "return" {
        return GFX_KEY_ENTER
    }
    if low == "esc" || low == "escape" {
        return GFX_KEY_ESC
    }
    if low == "space" {
        return GFX_KEY_SPACE
    }
    if low == "tab" {
        return GFX_KEY_TAB
    }
    if low == "backspace" {
        return GFX_KEY_BACKSPACE
    }
    if low == "shift" {
        return GFX_KEY_SHIFT
    }
    if low == "ctrl" || low == "control" {
        return GFX_KEY_CTRL
    }
    if low == "alt" {
        return GFX_KEY_ALT
    }
    if low == "home" {
        return GFX_KEY_HOME
    }
    if low == "end" {
        return GFX_KEY_END
    }
    if low == "pgup" {
        return GFX_KEY_PGUP
    }
    if low == "pgdn" {
        return GFX_KEY_PGDN
    }
    if tok.len() == 1 {
        let b = gfx_byte_value(tok[0])
        // Normalize letters to uppercase logical keys (matches the X11 backend,
        // which maps both 'a' and 'A' keysyms to 'A').
        if b >= 97 && b <= 122 {
            return b - 32
        }
        return b
    }
        -1
}

fn gfx_input_parse_key(tok: String) -> Result<Int, String> {
    let named = gfx_input_key_name(tok)
    if named >= 0 {
        return Result::Ok(named)
    }
    match tok.parse_int() {
        Option::Some(v) => {
            if v >= 0 && v < GFX_KEY_LIMIT {
                return Result::Ok(v)
            }
            Result::Err("key code " + tok + " out of range (0.." + str(GFX_KEY_LIMIT - 1) + ")")
        }
        Option::None => Result::Err("unknown key '" + tok + "'"),
    }
}

fn gfx_input_parse_num(tok: String, what: String, line_no: Int) -> Result<Int, String> {
    match tok.parse_int() {
        Option::Some(v) => Result::Ok(v),
        Option::None => Result::Err("input script line " + str(line_no) + ": expected " + what +
            ", got '" + tok + "'"),
    }
}

fn gfx_input_parse_key_line(tok: String, line_no: Int) -> Result<Int, String> {
    match gfx_input_parse_key(tok) {
        Result::Ok(v) => Result::Ok(v),
        Result::Err(e) => Result::Err("input script line " + str(line_no) + ": " + e),
    }
}

// Parse an input script from text.  Returns a clear Err on malformed lines.
fn gfx_input_script_parse(text: String) -> Result<InputScript, String> {
    // Raw (unsorted) events with their frame numbers.
    var raw_frames: Array<Int> = []
    var raw_events: Array<InputEvent> = []
    var horizon = 0
    let lines = text.split("\n")
    var ln = 0
    while ln < lines.len() {
        let line_no = ln + 1
        let line = lines[ln].trim()
        ln += 1
        if line.len() == 0 || line.starts_with("#") {
            continue
        }
        let toks = gfx_input_split_ws(line)
        if toks.len() == 0 {
            continue
        }
        if toks[0] == "frames" {
            if toks.len() != 2 {
                return Result::Err("input script line " + str(line_no) +
                    ": 'frames' expects one number")
            }
            let fc = gfx_input_parse_num(toks[1], "frame count", line_no)?
            if fc < 0 {
                return Result::Err("input script line " + str(line_no) +
                    ": frame count must be >= 0")
            }
            if fc > horizon {
                horizon = fc
            }
            continue
        }
        if toks[0] != "frame" {
            return Result::Err("input script line " + str(line_no) + ": expected 'frame' or " +
                "'frames', got '" + toks[0] + "'")
        }
        if toks.len() < 3 {
            return Result::Err("input script line " + str(line_no) +
                ": 'frame' needs a frame number and an action")
        }
        let frame = gfx_input_parse_num(toks[1], "frame number", line_no)?
        if frame < 0 {
            return Result::Err("input script line " + str(line_no) +
                ": frame number must be >= 0")
        }
        if frame > 1000000 {
            return Result::Err("input script line " + str(line_no) +
                ": frame number too large (limit 1000000)")
        }
        if frame + 1 > horizon {
            horizon = frame + 1
        }
        let action = toks[2]
        if action == "keydown" || action == "keyup" {
            if toks.len() != 4 {
                return Result::Err("input script line " + str(line_no) + ": " + action +
                    " expects one key")
            }
            let key = gfx_input_parse_key_line(toks[3], line_no)?
            if action == "keydown" {
                raw_events.push(InputEvent::KeyDown(key))
            } else {
                raw_events.push(InputEvent::KeyUp(key))
            }
            raw_frames.push(frame)
        } else if action == "mousemove" {
            if toks.len() != 5 {
                return Result::Err("input script line " + str(line_no) +
                    ": mousemove expects x and y")
            }
            let mx = gfx_input_parse_num(toks[3], "x coordinate", line_no)?
            let my = gfx_input_parse_num(toks[4], "y coordinate", line_no)?
            raw_events.push(InputEvent::MouseMove(mx, my))
            raw_frames.push(frame)
        } else if action == "mousedown" || action == "mouseup" {
            if toks.len() != 4 {
                return Result::Err("input script line " + str(line_no) + ": " + action +
                    " expects one button (1=left 2=middle 3=right)")
            }
            let btn = gfx_input_parse_num(toks[3], "mouse button", line_no)?
            if btn < 1 || btn > 3 {
                return Result::Err("input script line " + str(line_no) +
                    ": mouse button must be 1, 2 or 3")
            }
            if action == "mousedown" {
                raw_events.push(InputEvent::MouseDown(btn))
            } else {
                raw_events.push(InputEvent::MouseUp(btn))
            }
            raw_frames.push(frame)
        } else if action == "wheel" {
            if toks.len() != 4 {
                return Result::Err("input script line " + str(line_no) +
                    ": wheel expects a delta")
            }
            let delta = gfx_input_parse_num(toks[3], "wheel delta", line_no)?
            raw_events.push(InputEvent::Wheel(delta))
            raw_frames.push(frame)
        } else if action == "quit" {
            if toks.len() != 3 {
                return Result::Err("input script line " + str(line_no) + ": quit takes no arguments")
            }
            raw_events.push(InputEvent::Quit)
            raw_frames.push(frame)
        } else {
            return Result::Err("input script line " + str(line_no) + ": unknown action '" +
                action + "'")
        }
    }
    // Stable insertion sort raw entries by frame (scripts are small).
    let count = raw_frames.len()
    var a = 1
    while a < count {
        let kf = raw_frames[a]
        let ke = raw_events[a]
        var b = a - 1
        while b >= 0 && raw_frames[b] > kf {
            raw_frames[b + 1] = raw_frames[b]
            raw_events[b + 1] = raw_events[b]
            b -= 1
        }
        raw_frames[b + 1] = kf
        raw_events[b + 1] = ke
        a += 1
    }
    // Group events per frame.
    var frames: Array<Int> = []
    var grouped: Array<Array<InputEvent>> = []
    var i = 0
    while i < count {
        let fr = raw_frames[i]
        let ev = raw_events[i]
        if frames.len() > 0 && frames[frames.len() - 1] == fr {
            grouped[grouped.len() - 1].push(ev)
        } else {
            frames.push(fr)
            var one: Array<InputEvent> = []
            one.push(ev)
            grouped.push(one)
        }
        i += 1
    }
    Result::Ok(InputScript { frames: frames, frame_events: grouped, horizon: horizon })
}

// Parse an input script from a file path.
fn gfx_input_script_from_file(path: String) -> Result<InputScript, String> {
    match read_file(path) {
        Result::Ok(text) => gfx_input_script_parse(text),
        Result::Err(e) => Result::Err("input script '" + path + "': " + e),
    }
}

// Begin a frame and inject the events scheduled for `frame`, if any.
fn gfx_input_apply_script(state: InputState, script: InputScript, frame: Int) -> InputState {
    var s = gfx_input_begin_frame(state)
    var i = 0
    let n = script.frames.len()
    while i < n {
        if script.frames[i] == frame {
            s = gfx_input_apply(s, script.frame_events[i])
            break
        }
        i += 1
    }
    s
}
