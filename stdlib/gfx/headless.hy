// Headless rendering helpers: deterministic frame checkpoints, PNG export
// and hash lines.  No window system is involved.
//
// Typical headless game run (see examples/games/*.hy):
//   * parse a script with gfx_input_script_from_file / gfx_input_script_parse
//   * run `frames` fixed steps; at each checkpoint frame render the command
//     list with gfx_render(...), print "frame=<n> hash=<hex>" and optionally
//     write the PNG with gfx_capture_frame(...)
//
// Output lines contain only frame numbers and hashes, so goldens are
// deterministic across machines.
import "canvas.hy"
import "input.hy"
import "bytes.hy"

struct FrameCapture {
    frame: Int,
    width: Int,
    height: Int,
    hash: Int,
    path: String,
}

// Left-pad `n` (>= 0) with zeros to `width` digits.
fn gfx_zero_pad(n: Int, width: Int) -> String {
    var s = str(n)
    while s.len() < width {
        s = "0" + s
    }
    s
}

// Format a non-negative 64-bit hash as 16 lowercase hex digits.
fn gfx_hex64(v: Int) -> String {
    let digits = "0123456789abcdef"
    var out = ""
    var shift = 60
    while shift >= 0 {
        let d = (v >> shift) & 0xF
        out = out + digits[d]
        shift -= 4
    }
    out
}

// Parse a checkpoint specification: "all" selects every frame 0..total-1;
// otherwise a comma-separated list of frame numbers such as "0,10,30".
// Returns sorted unique frames within 0..total-1.
fn gfx_parse_checkpoints(spec: String, total: Int) -> Result<Array<Int>, String> {
    if total < 0 {
        return Result::Err("checkpoint: total frame count must be >= 0")
    }
    var out: Array<Int> = []
    let trimmed = spec.trim()
    if trimmed == "all" {
        var i = 0
        while i < total {
            out.push(i)
            i += 1
        }
        return Result::Ok(out)
    }
    if trimmed == "none" || trimmed.len() == 0 {
        return Result::Ok(out)
    }
    for part in trimmed.split(",") {
        let tok = part.trim()
        if tok.len() == 0 {
            return Result::Err("checkpoint: empty frame number in '" + spec + "'")
        }
        let f = match tok.parse_int() {
            Option::Some(v) => v,
            Option::None => {
                return Result::Err("checkpoint: invalid frame number '" + tok + "'")
            }
        }
        if f < 0 || f >= total {
            return Result::Err("checkpoint: frame " + str(f) + " outside 0.." +
                str(total - 1))
        }
        if !gfx_in_checkpoints(out, f) {
            out.push(f)
        }
    }
    out.sort()
    Result::Ok(out)
}

// True when `frame` is in the sorted checkpoint list.
fn gfx_in_checkpoints(checkpoints: Array<Int>, frame: Int) -> Bool {
    for c in checkpoints {
        if c == frame {
            return true
        }
    }
    false
}

// Path for a frame snapshot: "<dir>/<prefix>-<frame padded to 4>.png".
// An empty `dir` means the current directory.
fn gfx_capture_path(dir: String, prefix: String, frame: Int) -> String {
    let name = prefix + "-" + gfx_zero_pad(frame, 4) + ".png"
    if dir.len() == 0 {
        return name
    }
    if dir.ends_with("/") {
        return dir + name
    }
    dir + "/" + name
}

// Render `canvas` at checkpoint `frame`: compute the pixel hash and optionally
// write a PNG snapshot (when `png_dir` is non-empty).  Returns the capture
// record; the caller prints the deterministic "frame=..." line.
fn gfx_capture_frame(
    canvas: Canvas, frame: Int, png_dir: String, prefix: String,
) -> Result<FrameCapture, String> {
    let h = canvas.hash()
    var path = ""
    if png_dir.len() > 0 {
        path = gfx_capture_path(png_dir, prefix, frame)
        match canvas.save_png(path) {
            Result::Ok(_) => {}
            Result::Err(e) => {
                return Result::Err(e)
            }
        }
    }
    Result::Ok(FrameCapture {
            frame: frame,
            width: canvas.w,
            height: canvas.h,
            hash: h,
            path: path,
        })
}

// Deterministic one-line checkpoint summary:
//   "frame=12 size=320x240 hash=0123456789abcdef png=<path>"
// `png=<path>` is omitted when no PNG was written.
fn gfx_capture_line(cap: FrameCapture) -> String {
    var line = "frame=" + str(cap.frame) + " size=" + str(cap.width) + "x" + str(cap.height) +
        " hash=" + gfx_hex64(cap.hash)
    if cap.path.len() > 0 {
        line = line + " png=" + cap.path
    }
    line
}
