// Range patterns: inclusive/exclusive bounds, negative and open-ended bounds,
// or-patterns and guards with ranges, nested enum payloads, if let/while let,
// and wildcard-free exhaustiveness.

enum Wrap {
    W(Option<Int>),
    N,
}

fn classify(n: Int) -> String {
    match n {
            -100..= -1 => "negative",
        0 => "zero",
        1..=9 => "small",
        10..=19 => "medium",
        _ => "large",
    }
}

fn edges(n: Int) -> String {
    match n {
        0..5 => "0-4",
        5..=9 => "5-9",
        _ => "other",
    }
}

fn neg_edges(n: Int) -> String {
    match n {
            -10..= -1 => "tiny-neg",
            -100.. -10 => "neg",
        _ => "other",
    }
}

fn mixed(n: Int) -> String {
    match n {
            -1 | 0..=9 | 100..=109 => "hit",
        _ => "miss",
    }
}

// Open-ended bounds: < 0, 0..=9 and >= 10 together cover every Int, so this
// match is exhaustive without a wildcard arm.
fn sign(o: Option<Int>) -> String {
    match o {
        Option::Some(..0) => "neg",
        Option::Some(0..=9) => "small",
        Option::Some(10..) => "big",
        Option::None => "none",
    }
}

// `..MAX` is exclusive, so the MAX literal arm is needed for exhaustiveness.
fn upto_max(o: Option<Int>) -> String {
    match o {
        Option::Some(9223372036854775807) => "max",
        Option::Some(..9223372036854775807) => "rest",
        Option::None => "none",
    }
}

fn nested(w: Wrap) -> String {
    match w {
        Wrap::W(Option::Some(..0)) => "neg",
        Wrap::W(Option::Some(0..=9)) => "small",
        Wrap::W(Option::Some(10..)) => "big",
        Wrap::W(Option::None) => "none",
        Wrap::N => "wrap-none",
    }
}

fn guarded(n: Int, skip: Bool) -> String {
    match n {
        0..=9 if skip => "guarded-skip",
        0..=9 => "small",
        10..=19 if !skip => "big-unguarded",
        _ => "other",
    }
}

fn observe(n: Int, flag: Bool) -> Bool {
    println("  observe {}", n)
    flag
}

fn guard_once(n: Int) -> String {
    match n {
        0..=9 if observe(n, n % 2 == 0) => "even-small",
        10..=19 if observe(n, true) => "ten-ish",
        _ => "other",
    }
}

fn eval_once(n: Int) -> Int {
    println("  eval {}", n)
    n
}

fn iflet_range(n: Int) -> String {
    if let 0..=9 = n {
        "small"
    } else if let 10..=19 = n {
        "medium"
    } else {
        "other"
    }
}

// Top-level open-ended ranges: `..0` and `0..=9` and `10..` cover every Int.
fn open_neg(n: Int) -> String {
    match n {
            ..0 => "neg",
        0..=9 => "small",
        10.. => "big",
    }
}

fn while_range(nums: Array<Int>) -> Int {
    var i = 0
    var sum = 0
    while let 0..=9 = nums[i] {
        sum += nums[i]
        i += 1
        if i >= nums.len() {
            break
        }
    }
    sum
}

fn main() {
    for n in [-200,-100,-1, 0, 1, 9, 10, 19, 20] {
        println("classify {} -> {}", n, classify(n))
    }
    for n in [-11,-10,-1, 0, 4, 5, 9, 10] {
        println("edges {} -> {}", n, edges(n))
    }
    for n in [-101,-100,-11,-10,-1, 0] {
        println("neg-edges {} -> {}", n, neg_edges(n))
    }
    for n in [-1, 0, 9, 10, 100, 109, 110] {
        println("mixed {} -> {}", n, mixed(n))
    }
    let mn = -9223372036854775807 - 1
    let mx = 9223372036854775807
    for o in [Option::Some(mn), Option::Some(-1), Option::Some(0), Option::Some(9), Option::Some(10), Option::Some(mx), Option::None] {
        println("sign -> {}", sign(o))
    }
    for o in [Option::Some(mx), Option::Some(mx - 1), Option::Some(mn), Option::None] {
        println("upto-max -> {}", upto_max(o))
    }
    for w in [Wrap::W(Option::Some(-5)), Wrap::W(Option::Some(0)), Wrap::W(Option::Some(9)), Wrap::W(Option::Some(10)), Wrap::W(Option::None), Wrap::N] {
        println("nested -> {}", nested(w))
    }
    println("guarded {} {} {}", guarded(5, true), guarded(5, false), guarded(10, true))
    println("guarded2 {} {}", guarded(10, false), guarded(20, false))
    for n in [4, 5, 12, 30] {
        println("guard-once {} -> {}", n, guard_once(n))
    }
    println("scrutinee -> {}", match eval_once(7) { 0..=9 => "small", _ => "other" })
    for n in [-1, 0, 9, 10, 19, 20] {
        println("iflet {} -> {}", n, iflet_range(n))
    }
    for n in [-5, 0, 10] {
        println("open {} -> {}", n, open_neg(n))
    }
    let a1 = [1, 2, 3, 10, 4]
    let a2 = [5, 6]
    let a3 = [10, 2]
    println("while {} {} {}", while_range(a1), while_range(a2), while_range(a3))
}
