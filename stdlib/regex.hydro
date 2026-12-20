// Hydrogen pure-H small regular-expression engine (stdlib).
//
// Byte-oriented backtracking engine compiled in a single pass to a small
// bytecode program.  Supported syntax:
//   literals, '.', '*', '+', '?', '|', groups '(...)', character classes
//   '[abc]', '[a-z]', '[^...]', anchors '^' and '$', escapes '\d' '\w' '\s'
//   '\D' '\W' '\S' and escaped metacharacters/literals ('\.', '\*', '\\', ...).
//
// Semantics are leftmost-first (Perl-style): returns the earliest starting
// position that can match, preferring the first alternative and greedy
// quantifiers.  Matching is byte-based; one byte is matched at a time (no
// Unicode codepoint classes, no multi-byte characters).  Inline flags, lazy
// quantifiers, '{m,n}', backreferences, look-around, non-capturing groups and
// Unicode classes are not supported and produce a descriptive Err from
// Regex::new.
//
//   let re = Regex::new("(\\w+)@(\\w+)\\.com")?
//   println("{}", re.is_match("a@b.com"))
//   println("{}", re.replace_all("a@b.com c@d.com", "$2:$1"))
//
// Failure memoization: the matcher marks every visited (instruction, text
// position) state and never re-enters it, so a single search explores at most
// program_size * (text_length + 1) states instead of exponential backtracking;
// nested-quantifier patterns such as (a*)*b terminate quickly.  find_all and
// replace_all scan in one pass and clear only the visited states touched by
// the previous match.
//
// Nullable-loop caveat: cycle pruning also applies to a repetition whose body
// can match the empty string.  Such patterns terminate, but the chosen match
// end and captures can differ from engines that stop a loop immediately after
// a zero-width iteration (for example (x||y)* on "xy" matches "xy" here because
// the engine backtracks past the empty alternative).  Non-nullable loops follow
// standard leftmost-first greedy backtracking.
//
// Limits (Regex::new returns a clear Err beyond them): pattern <= 4096 bytes,
// <= 32 capture groups (hence <= 32 nesting levels of groups), <= 4096
// program instructions.  Compilation is linear in the pattern length; matching
// uses O(program_size * text_length) bits for the visited set.

const REGEX_MAX_PATTERN_BYTES: Int = 4096
const REGEX_MAX_GROUPS: Int = 32
const REGEX_MAX_DEPTH: Int = 32
const REGEX_MAX_PROGRAM: Int = 4096
const REGEX_MAX_TOUCHED: Int = 262144

const RE_OP_CHAR: Int = 0
const RE_OP_ANY: Int = 1
const RE_OP_CLASS: Int = 2
const RE_OP_SPLIT: Int = 3
const RE_OP_JMP: Int = 4
const RE_OP_SAVE: Int = 5
const RE_OP_MATCH: Int = 6
const RE_OP_BOL: Int = 7
const RE_OP_EOL: Int = 8

// One matched span; `start`/`end` are byte offsets into the searched text,
// with `end` exclusive (so the match is text.slice(start, end)).
struct Match {
    start: Int,
    end: Int,
}

// Character class: `ranges` is a flat [lo, hi, lo, hi, ...] of one-byte
// strings; `negated` inverts membership.
struct RegexCharClass {
    negated: Bool,
    ranges: Array<String>,
}

// One bytecode instruction.  `x`/`y` are jump or save-slot operands, `ch` is a
// literal byte for CHAR, `cls` is a class index for CLASS.
struct RegexInst {
    op: Int,
    x: Int,
    y: Int,
    ch: String,
    cls: Int,
}

// Compilation frame for one group / the top level while compiling alternation.
struct RegexFrame {
    group: Int,
    split_pc: Int,
    jump_base: Int,
    atom_slot: Int,
}

// Result of parsing one character class starting at '['.
struct RegexClassParse {
    next: Int,
    cls: RegexCharClass,
    err: String,
}

// Compiled regular expression.  Create with Regex::new(pattern).
struct Regex {
    insts: Array<RegexInst>,
    classes: Array<RegexCharClass>,
    groups: Int,
}

fn regex_is_digit_str(c: String) -> Bool {
    c >= "0" && c <= "9"
}

fn regex_digit_value(c: String) -> Int {
    match c.parse_int() {
        Option::Some(v) => v,
        Option::None => 0,
    }
}

// Escape sequences that denote a literal character; "" means unsupported.
fn regex_escape_literal(c: String) -> String {
    if c == "n" {
        return "\n"
    }
    if c == "t" {
        return "\t"
    }
    if c == "r" {
        return "\r"
    }
    if c == "f" {
        return "\x0c"
    }
    if c == "v" {
        return "\x0b"
    }
    if c == "0" {
        return "\0"
    }
    if c >= "a" && c <= "z" {
        return ""
    }
    if c >= "A" && c <= "Z" {
        return ""
    }
    if c >= "0" && c <= "9" {
        return ""
    }
    c
}

// Flat range pairs for the positive shorthand escapes.
fn regex_shorthand_ranges(c: String) -> Array<String> {
    if c == "d" {
        return ["0", "9"]
    }
    if c == "w" {
        return ["0", "9", "A", "Z", "_", "_", "a", "z"]
    }
    // \s: HT..CR plus space.
    return ["\t", "\r", " ", " "]
}

fn regex_peek_at(pattern: String, i: Int) -> String {
    if i < 0 || i >= pattern.len() {
        return ""
    }
    pattern[i]
}

// Parse a character class starting at `start` (which must be '[').  `next` is
// the index just past the closing ']'.
fn regex_parse_class_at(pattern: String, start: Int) -> RegexClassParse {
    var pos = start + 1
    var negated = false
    if regex_peek_at(pattern, pos) == "^" {
        negated = true
        pos += 1
    }
    var ranges: Array<String> = []
    var first = true
    loop {
        let c = regex_peek_at(pattern, pos)
        if c == "" {
            return RegexClassParse {
                next: pos,
                cls: RegexCharClass { negated: negated, ranges: ranges },
                err: "unclosed character class: missing ']'",
            }
        }
        if c == "]" && !first {
            pos += 1
            break
        }
        first = false
        var lo = ""
        if c == "\\" {
            let e = regex_peek_at(pattern, pos + 1)
            if e == "" {
                return RegexClassParse {
                    next: pos,
                    cls: RegexCharClass { negated: negated, ranges: ranges },
                    err: "trailing backslash in character class",
                }
            }
            if e == "d" || e == "w" || e == "s" {
                pos += 2
                let rs = regex_shorthand_ranges(e)
                for i in 0..rs.len() {
                    ranges.push(rs[i])
                }
                continue
            }
            if e == "D" || e == "W" || e == "S" {
                return RegexClassParse {
                    next: pos,
                    cls: RegexCharClass { negated: negated, ranges: ranges },
                    err: "negated shorthand '\\" + e +
                        "' is not supported inside a character class; use [^...]",
                }
            }
            lo = regex_escape_literal(e)
            if lo == "" {
                return RegexClassParse {
                    next: pos,
                    cls: RegexCharClass { negated: negated, ranges: ranges },
                    err: "unsupported escape '\\" + e + "' in character class",
                }
            }
            pos += 2
        } else {
            pos += 1
            lo = c
        }
        if regex_peek_at(pattern, pos) == "-" && regex_peek_at(pattern, pos + 1) != "]" &&
            regex_peek_at(pattern, pos + 1) != "" {
            pos += 1
            let e = regex_peek_at(pattern, pos)
            var hi = ""
            if e == "\\" {
                let e2 = regex_peek_at(pattern, pos + 1)
                if e2 == "" {
                    return RegexClassParse {
                        next: pos,
                        cls: RegexCharClass { negated: negated, ranges: ranges },
                        err: "trailing backslash in character class",
                    }
                }
                if e2 == "d" || e2 == "w" || e2 == "s" || e2 == "D" || e2 == "W" ||
                    e2 == "S" {
                    return RegexClassParse {
                        next: pos,
                        cls: RegexCharClass { negated: negated, ranges: ranges },
                        err: "shorthand escapes cannot be range endpoints in a character class",
                    }
                }
                hi = regex_escape_literal(e2)
                if hi == "" {
                    return RegexClassParse {
                        next: pos,
                        cls: RegexCharClass { negated: negated, ranges: ranges },
                        err: "unsupported escape '\\" + e2 + "' in character class",
                    }
                }
                pos += 2
            } else {
                pos += 1
                hi = e
            }
            if lo > hi {
                return RegexClassParse {
                    next: pos,
                    cls: RegexCharClass { negated: negated, ranges: ranges },
                    err: "invalid character range '" + lo + "-" + hi + "'",
                }
            }
            ranges.push(lo)
            ranges.push(hi)
        } else {
            ranges.push(lo)
            ranges.push(lo)
        }
    }
    RegexClassParse {
        next: pos,
        cls: RegexCharClass { negated: negated, ranges: ranges },
        err: "",
    }
}

fn regex_class_matches(cls: RegexCharClass, c: String) -> Bool {
    var hit = false
    var i = 0
    while i + 1 < cls.ranges.len() {
        if c >= cls.ranges[i] && c <= cls.ranges[i + 1] {
            hit = true
            break
        }
        i += 2
    }
    if cls.negated {
        return !hit
    }
    hit
}

// Scan `text` for matches whose start is at or after `from_pos`, returning
// each match's capture slots [start0, end0, start1, end1, ...] (-1 when a
// group did not participate).  `limit` caps the number of matches (0 = all).
//
// The engine explores a (pc, pos) state at most once per search: a state that
// failed cannot succeed from a later start, so a single search is bounded by
// program_size * (text_len + 1) states.  Only states touched by the previous
// successful search are cleared before the next one; a search that fails ends
// the scan, so its marks are never cleared.
fn regex_scan(re: Regex, text: String, from_pos: Int, limit: Int) -> Array<Array<Int>> {
    var results: Array<Array<Int>> = []
    let tlen = text.len()
    let ninst = re.insts.len()
    if ninst == 0 {
        return results
    }
    let nslots = (re.groups + 1) * 2
    let stride = tlen + 1
    var visited: Array<Bool> = filled_array(false, ninst * stride)
    var touched: Array<Int> = []
    var touched_overflow = false
    var search_from = from_pos
    if search_from < 0 {
        search_from = 0
    }
    while search_from <= tlen {
        if touched.len() > 0 || touched_overflow {
            if touched_overflow {
                visited = filled_array(false, ninst * stride)
            } else {
                for i in 0..touched.len() {
                    visited[touched[i]] = false
                }
            }
            touched.clear()
            touched_overflow = false
        }
        var found = false
        var match_caps: Array<Int> = []
        var start = search_from
        while start <= tlen && !found {
            if !visited[start] {
                var caps: Array<Int> = filled_array(-1, nslots)
                var st_pc: Array<Int> = []
                var st_pos: Array<Int> = []
                var st_caps: Array<Array<Int>> = []
                var pc = 0
                var pos = start
                var running = true
                while running {
                    var failed = false
                    if pc < 0 || pc >= ninst || pos < 0 || pos > tlen {
                        failed = true
                    } else {
                        let vi = pc * stride + pos
                        if visited[vi] {
                            failed = true
                        } else {
                            visited[vi] = true
                            if touched.len() < REGEX_MAX_TOUCHED {
                                touched.push(vi)
                            } else {
                                touched_overflow = true
                            }
                            let inst = re.insts[pc]
                            let op = inst.op
                            if op == RE_OP_CHAR {
                                if pos < tlen && text[pos] == inst.ch {
                                    pc += 1
                                    pos += 1
                                } else {
                                    failed = true
                                }
                            } else if op == RE_OP_ANY {
                                if pos < tlen && text[pos] != "\n" {
                                    pc += 1
                                    pos += 1
                                } else {
                                    failed = true
                                }
                            } else if op == RE_OP_CLASS {
                                if pos < tlen && regex_class_matches(re.classes[inst.cls], text[pos]) {
                                    pc += 1
                                    pos += 1
                                } else {
                                    failed = true
                                }
                            } else if op == RE_OP_BOL {
                                if pos == 0 {
                                    pc += 1
                                } else {
                                    failed = true
                                }
                            } else if op == RE_OP_EOL {
                                if pos == tlen {
                                    pc += 1
                                } else {
                                    failed = true
                                }
                            } else if op == RE_OP_JMP {
                                pc = inst.x
                            } else if op == RE_OP_SPLIT {
                                st_pc.push(inst.y)
                                st_pos.push(pos)
                                st_caps.push(caps)
                                pc = inst.x
                            } else if op == RE_OP_SAVE {
                                if inst.x < 0 || inst.x >= nslots {
                                    failed = true
                                } else {
                                    caps[inst.x] = pos
                                    pc += 1
                                }
                            } else if op == RE_OP_MATCH {
                                found = true
                                match_caps = caps
                                running = false
                            } else {
                                failed = true
                            }
                        }
                    }
                    if failed {
                        if st_pc.len() == 0 {
                            running = false
                        } else {
                            pc = st_pc.pop().unwrap()
                            pos = st_pos.pop().unwrap()
                            caps = st_caps.pop().unwrap()
                        }
                    }
                }
            }
            start += 1
        }
        if !found {
            break
        }
        results.push(match_caps)
        if limit > 0 && results.len() >= limit {
            break
        }
        let ms = match_caps[0]
        let me = match_caps[1]
        if me == ms {
            if me < tlen {
                search_from = me + 1
            } else {
                break
            }
        } else {
            search_from = me
        }
    }
    results
}

fn regex_join_parts(parts: Array<String>, lo: Int, hi: Int) -> String {
    let n = hi - lo
    if n <= 0 {
        return ""
    }
    if n == 1 {
        return parts[lo]
    }
    let mid = lo + n / 2
    regex_join_parts(parts, lo, mid) + regex_join_parts(parts, mid, hi)
}

fn regex_expand_replacement(
    re: Regex,
    text: String,
    caps: Array<Int>,
    replacement: String,
) -> String {
    var parts: Array<String> = []
    let n = replacement.len()
    var i = 0
    var lit_start = 0
    while i < n {
        if replacement[i] != "$" {
            i += 1
            continue
        }
        if i > lit_start {
            parts.push(replacement.slice(lit_start, i))
        }
        if i + 1 >= n {
            parts.push("$")
            i += 1
            lit_start = i
            continue
        }
        let d = replacement[i + 1]
        if d == "$" {
            parts.push("$")
            i += 2
            lit_start = i
            continue
        }
        if regex_is_digit_str(d) {
            var j = i + 1
            var num = 0
            while j < n && regex_is_digit_str(replacement[j]) {
                if num < 100000 {
                    num = num * 10 + regex_digit_value(replacement[j])
                }
                j += 1
            }
            if num >= 0 && num <= re.groups {
                let gs = caps[2 * num]
                let ge = caps[2 * num + 1]
                if gs >= 0 && ge >= gs {
                    parts.push(text.slice(gs, ge))
                }
            } else {
                parts.push(replacement.slice(i, j))
            }
            i = j
            lit_start = j
            continue
        }
        parts.push("$")
        i += 1
        lit_start = i
        continue
    }
    if lit_start < n {
        parts.push(replacement.slice(lit_start, n))
    }
    regex_join_parts(parts, 0, parts.len())
}

impl Regex {
    // Compile `pattern`.  Returns Err with a descriptive message for malformed
    // or unsupported syntax and for patterns over the documented limits.
    fn new(pattern: String) -> Result<Regex, String> {
        if pattern.len() > REGEX_MAX_PATTERN_BYTES {
            return Result::Err(
                "pattern is too long (limit " + str(REGEX_MAX_PATTERN_BYTES) + " bytes)"
            )
        }
        var insts: Array<RegexInst> = []
        var classes: Array<RegexCharClass> = []
        var jumps: Array<Int> = []
        var frames: Array<RegexFrame> = []
        var groups = 0
        var pos = 0
        // The whole-match capture (slot 0) opens before the top-level code.
        insts.push(RegexInst { op: RE_OP_SAVE, x: 0, y: 0, ch: "", cls: 0 })
        // Every nesting level starts with a SPLIT placeholder; without an
        // alternation it is turned back into a plain JMP at level end.
        let top_split = insts.len()
        insts.push(RegexInst { op: RE_OP_SPLIT, x: top_split + 1, y: top_split + 1, ch: "", cls: 0 })
        frames.push(RegexFrame {
                group: 0,
                split_pc: top_split,
                jump_base: 0,
                atom_slot: -1,
            })
        var last_atom = -1
        var after_quantifier = false
        while pos < pattern.len() {
            if insts.len() > REGEX_MAX_PROGRAM {
                return Result::Err(
                    "pattern is too complex (limit " + str(REGEX_MAX_PROGRAM) + " instructions)"
                )
            }
            let c = pattern[pos]
            if c == "|" {
                let fr = frames[frames.len() - 1]
                let jmp_pc = insts.len()
                insts.push(RegexInst { op: RE_OP_JMP, x: 0, y: 0, ch: "", cls: 0 })
                jumps.push(jmp_pc)
                let new_split = insts.len()
                insts.push(RegexInst {
                        op: RE_OP_SPLIT,
                        x: new_split + 1,
                        y: new_split + 1,
                        ch: "",
                        cls: 0,
                    })
                insts[fr.split_pc].x = fr.split_pc + 1
                insts[fr.split_pc].y = new_split
                frames[frames.len() - 1].split_pc = new_split
                last_atom = -1
                after_quantifier = false
                pos += 1
                continue
            }
            if c == ")" {
                if frames.len() <= 1 {
                    return Result::Err("unmatched ')'")
                }
                let fr = frames.pop().unwrap()
                let end_pc = insts.len()
                // The current split marks the start of the last alternative:
                // no further alternative follows, so it becomes a plain JMP.
                insts[fr.split_pc].op = RE_OP_JMP
                insts[fr.split_pc].x = fr.split_pc + 1
                var ji = fr.jump_base
                while ji < jumps.len() {
                    insts[jumps[ji]].x = end_pc
                    ji += 1
                }
                while jumps.len() > fr.jump_base {
                    let dropped = jumps.pop()
                }
                insts.push(RegexInst {
                        op: RE_OP_SAVE,
                        x: 2 * fr.group + 1,
                        y: 0,
                        ch: "",
                        cls: 0,
                    })
                last_atom = fr.atom_slot
                after_quantifier = false
                pos += 1
                continue
            }
            if c == "*" || c == "+" || c == "?" {
                if after_quantifier {
                    return Result::Err(
                        "multiple quantifiers on one atom are not supported; wrap the atom in a group"
                    )
                }
                if last_atom < 0 {
                    return Result::Err("quantifier '" + c + "' has nothing to repeat")
                }
                if regex_peek_at(pattern, pos + 1) == "?" {
                    return Result::Err("lazy quantifiers ('" + c + "?') are not supported")
                }
                let body_start = last_atom + 1
                if c == "*" {
                    let jmp_pc = insts.len()
                    insts.push(RegexInst { op: RE_OP_JMP, x: last_atom, y: 0, ch: "", cls: 0 })
                    insts[last_atom] = RegexInst {
                        op: RE_OP_SPLIT,
                        x: body_start,
                        y: jmp_pc + 1,
                        ch: "",
                        cls: 0,
                    }
                } else if c == "+" {
                    let split_pc = insts.len()
                    insts.push(RegexInst {
                            op: RE_OP_SPLIT,
                            x: body_start,
                            y: split_pc + 1,
                            ch: "",
                            cls: 0,
                        })
                } else {
                    insts[last_atom] = RegexInst {
                        op: RE_OP_SPLIT,
                        x: body_start,
                        y: insts.len(),
                        ch: "",
                        cls: 0,
                    }
                }
                last_atom = -1
                after_quantifier = true
                pos += 1
                continue
            }
            after_quantifier = false
            if c == "." || c == "^" || c == "$" {
                let slot = insts.len()
                insts.push(RegexInst { op: RE_OP_JMP, x: slot + 1, y: 0, ch: "", cls: 0 })
                var op = RE_OP_ANY
                if c == "^" {
                    op = RE_OP_BOL
                } else if c == "$" {
                    op = RE_OP_EOL
                }
                insts.push(RegexInst { op: op, x: 0, y: 0, ch: "", cls: 0 })
                last_atom = slot
                pos += 1
                continue
            }
            if c == "(" {
                if frames.len() - 1 >= REGEX_MAX_DEPTH {
                    return Result::Err(
                        "pattern is nested too deeply (limit " + str(REGEX_MAX_DEPTH) + ")"
                    )
                }
                if regex_peek_at(pattern, pos + 1) == "?" {
                    return Result::Err(
                        "group extensions such as '(?:' or '(?i)' are not supported"
                    )
                }
                groups += 1
                if groups > REGEX_MAX_GROUPS {
                    return Result::Err(
                        "too many capture groups (limit " + str(REGEX_MAX_GROUPS) + ")"
                    )
                }
                let g = groups
                let slot = insts.len()
                insts.push(RegexInst { op: RE_OP_JMP, x: slot + 1, y: 0, ch: "", cls: 0 })
                insts.push(RegexInst { op: RE_OP_SAVE, x: 2 * g, y: 0, ch: "", cls: 0 })
                let fs = insts.len()
                insts.push(RegexInst {
                        op: RE_OP_SPLIT,
                        x: fs + 1,
                        y: fs + 1,
                        ch: "",
                        cls: 0,
                    })
                frames.push(RegexFrame {
                        group: g,
                        split_pc: fs,
                        jump_base: jumps.len(),
                        atom_slot: slot,
                    })
                last_atom = -1
                pos += 1
                continue
            }
            if c == "[" {
                let res = regex_parse_class_at(pattern, pos)
                if res.err != "" {
                    return Result::Err(res.err)
                }
                let slot = insts.len()
                insts.push(RegexInst { op: RE_OP_JMP, x: slot + 1, y: 0, ch: "", cls: 0 })
                classes.push(res.cls)
                insts.push(RegexInst {
                        op: RE_OP_CLASS,
                        x: 0,
                        y: 0,
                        ch: "",
                        cls: classes.len() - 1,
                    })
                last_atom = slot
                pos = res.next
                continue
            }
            if c == "\\" {
                let e = regex_peek_at(pattern, pos + 1)
                if e == "" {
                    return Result::Err("trailing backslash at end of pattern")
                }
                if e == "d" || e == "D" || e == "w" || e == "W" || e == "s" || e == "S" {
                    var negated = false
                    var base = e
                    if e == "D" {
                        negated = true
                        base = "d"
                    } else if e == "W" {
                        negated = true
                        base = "w"
                    } else if e == "S" {
                        negated = true
                        base = "s"
                    }
                    let slot = insts.len()
                    insts.push(RegexInst { op: RE_OP_JMP, x: slot + 1, y: 0, ch: "", cls: 0 })
                    classes.push(RegexCharClass {
                            negated: negated,
                            ranges: regex_shorthand_ranges(base),
                        })
                    insts.push(RegexInst {
                            op: RE_OP_CLASS,
                            x: 0,
                            y: 0,
                            ch: "",
                            cls: classes.len() - 1,
                        })
                    last_atom = slot
                    pos += 2
                    continue
                }
                let lit = regex_escape_literal(e)
                if lit == "" {
                    return Result::Err("unsupported escape '\\" + e + "'")
                }
                let slot = insts.len()
                insts.push(RegexInst { op: RE_OP_JMP, x: slot + 1, y: 0, ch: "", cls: 0 })
                insts.push(RegexInst { op: RE_OP_CHAR, x: 0, y: 0, ch: lit, cls: 0 })
                last_atom = slot
                pos += 2
                continue
            }
            if c == "{" {
                return Result::Err(
                    "repetition quantifiers '{...}' are not supported; escape '{' to match a literal brace"
                )
            }
            // Literals (including ']' and '}' outside a class).
            let slot = insts.len()
            insts.push(RegexInst { op: RE_OP_JMP, x: slot + 1, y: 0, ch: "", cls: 0 })
            insts.push(RegexInst { op: RE_OP_CHAR, x: 0, y: 0, ch: c, cls: 0 })
            last_atom = slot
            pos += 1
        }
        if frames.len() > 1 {
            return Result::Err("unclosed group: missing ')'")
        }
        // Finalize the top-level frame.
        let top = frames.pop().unwrap()
        let end_pc = insts.len()
        insts[top.split_pc].op = RE_OP_JMP
        insts[top.split_pc].x = top.split_pc + 1
        var ji = top.jump_base
        while ji < jumps.len() {
            insts[jumps[ji]].x = end_pc
            ji += 1
        }
        while jumps.len() > top.jump_base {
            let dropped = jumps.pop()
        }
        insts.push(RegexInst { op: RE_OP_SAVE, x: 1, y: 0, ch: "", cls: 0 })
        insts.push(RegexInst { op: RE_OP_MATCH, x: 0, y: 0, ch: "", cls: 0 })
        if insts.len() > REGEX_MAX_PROGRAM {
            return Result::Err(
                "pattern is too complex (limit " + str(REGEX_MAX_PROGRAM) + " instructions)"
            )
        }
        Result::Ok(Regex { insts: insts, classes: classes, groups: groups })
    }

    // True when the pattern matches anywhere in `text`.
    fn is_match(self, text: String) -> Bool {
        regex_scan(self, text, 0, 1).len() > 0
    }

    // Leftmost match in `text`, or None.
    fn find(self, text: String) -> Option<Match> {
        let all = regex_scan(self, text, 0, 1)
        if all.len() == 0 {
            return Option::None
        }
        let caps = all[0]
        Option::Some(Match { start: caps[0], end: caps[1] })
    }

    // All non-overlapping matches from left to right.  After an empty match the
    // scan advances by one byte (so /a*/ on "ba" finds 0..0, 1..2, 2..2).
    fn find_all(self, text: String) -> Array<Match> {
        var out: Array<Match> = []
        let all = regex_scan(self, text, 0, 0)
        for caps in all {
            out.push(Match { start: caps[0], end: caps[1] })
        }
        out
    }

    // Replace every non-overlapping match in `text` with `replacement`.
    // Replacement syntax: `$0`/`$1`..`$N` insert the corresponding capture
    // (group 0 is the whole match; an unmatched group inserts nothing), `$$`
    // inserts a literal '$', and an out-of-range `$N` is copied literally.
    fn replace_all(self, text: String, replacement: String) -> String {
        var parts: Array<String> = []
        let tlen = text.len()
        let all = regex_scan(self, text, 0, 0)
        var last = 0
        for caps in all {
            let ms = caps[0]
            let me = caps[1]
            if ms > last {
                parts.push(text.slice(last, ms))
            }
            parts.push(regex_expand_replacement(self, text, caps, replacement))
            last = me
        }
        if last < tlen {
            parts.push(text.slice(last, tlen))
        }
        regex_join_parts(parts, 0, parts.len())
    }

    // Number of capture groups (not counting group 0 / the whole match).
    fn group_count(self) -> Int {
        self.groups
    }
}
