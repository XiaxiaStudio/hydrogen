// Range pattern edge cases: negative bounds, open-ended and unbounded `..`
// ranges, inclusive/exclusive boundaries at the Int limits, or-patterns with
// ranges, guards, if let/while let, and nested range patterns in enum payloads.

enum Boxed {
    Val(Option<Int>),
    None,
}

fn classify(n: Int) -> String {
    match n {
            .. -10 => "below -10",
            -10..= -1 => "neg",
        0 => "zero",
        1..=10 => "small",
        11.. => "large",
    }
}

fn edges(n: Int) -> String {
    match n {
            -5.. -1 => "neg-excl",
            -1..=0 => "around",
        1..3 => "1-2",
        _ => "rest",
    }
}

fn catch_all(n: Int) -> String {
    match n {
            .. -99 => "low",
            -99..=99 => "mid",
        100.. => "high",
    }
}

fn guard_range(n: Int, flag: Bool) -> String {
    match n {
            -100..0 if flag => "neg-flag",
            -100..0 => "neg",
        0..=100 if !flag => "pos-noflag",
        0..=100 => "pos",
        _ => "far",
    }
}

fn or_range(n: Int) -> String {
    match n {
            -9..= -7 | - 2..=2 | 100.. => "hit",
        _ => "miss",
    }
}

fn nested_range(o: Option<Int>) -> String {
    match o {
        Option::Some(-3..=3) => "tiny",
        Option::Some(4..) => "big",
        Option::Some(..0) => "neg",
        Option::None => "none",
    }
}

fn nested_enum(b: Boxed) -> String {
    match b {
        Boxed::Val(Option::Some(-1..=1)) => "small",
        Boxed::Val(Option::Some(.. -1)) => "neg",
        Boxed::Val(Option::Some(2..)) => "big",
        Boxed::Val(Option::None) => "none",
        Boxed::None => "outer-none",
    }
}

fn open_hi(n: Int) -> String {
    match n {
            ..= -100 => "low",
            -99..=0 => "mid",
        1.. => "high",
    }
}

fn iflet_range(n: Int) -> String {
    if let -5..5 = n {
        "mid"
    } else if let 5..=10 = n {
        "high"
    } else {
        "out"
    }
}

fn while_range(xs: Array<Int>) -> Int {
    var i = 0
    var sum = 0
    while let -2..=2 = xs[i] {
        sum += xs[i]
        i += 1
        if i >= xs.len() {
            break
        }
    }
    sum
}

fn single(n: Int) -> String {
    match n {
            -5..= -5 => "minus5",
            -4.. -3 => "pair",
        9223372036854775807 => "max",
        _ => "other",
    }
}

fn main() {
    let mn = -9223372036854775807 - 1
    let mx = 9223372036854775807
    for n in [mn,-11,-10,-5,-1, 0, 1, 10, 11, mx] {
        println("classify {} -> {}", n, classify(n))
    }
    for n in [-6,-5,-2,-1, 0, 1, 2, 3, 4] {
        println("edges {} -> {}", n, edges(n))
    }
    println("catch_all {} {} {}", catch_all(mn), catch_all(0), catch_all(mx))
    println("guards {} {} {} {}", guard_range(-5, true), guard_range(-5, false),
        guard_range(5, true), guard_range(5, false))
    println("guards2 {} {}", guard_range(200, true), guard_range(100, false))
    for n in [-10,-9,-8,-7,-2, 0, 2, 3, 99, 100, mx] {
        println("or {} -> {}", n, or_range(n))
    }
    for o in [Option::Some(-4), Option::Some(0), Option::Some(3), Option::Some(4), Option::None] {
        println("nested_range -> {}", nested_range(o))
    }
    for b in [Boxed::Val(Option::Some(0)), Boxed::Val(Option::Some(-5)),
        Boxed::Val(Option::Some(7)), Boxed::Val(Option::None), Boxed::None] {
        println("nested_enum -> {}", nested_enum(b))
    }
    for n in [-101,-100,-99, 0, 1] {
        println("open_hi {} -> {}", n, open_hi(n))
    }
    for n in [-6,-5, 0, 4, 5, 10, 11] {
        println("iflet {} -> {}", n, iflet_range(n))
    }
    let a1 = [1,-2, 2, 3, 0]
    let a2 = [3, 4]
    let a3 = [0, 0,-2]
    println("while {} {} {}", while_range(a1), while_range(a2), while_range(a3))
    println("single {} {} {}", single(mn), single(-5), single(mx))
}
