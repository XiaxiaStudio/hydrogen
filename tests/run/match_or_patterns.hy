enum Color { Red, Green, Blue }

enum Inner {
    A(Int),
    B(Int),
    C,
}

enum Outer {
    Wrap(Inner),
    Empty,
}

enum Pair {
    P(Int, Int),
    Q,
}

fn classify_int(n: Int) -> String {
    match n {
            -2 | - 1 => "negative",
        0 | 1 | 2 => "small",
        10 => "ten",
        11 | 12 => "eleven-or-twelve",
        _ => "other",
    }
}

fn classify_string(s: String) -> String {
    match s {
        "yes" | "y" => "affirmative",
        "no" | "n" => "negative",
        "" => "empty",
        _ => "unknown",
    }
}

fn classify_bool(b: Bool) -> String {
    match b {
        true | false => "bool",
    }
}

fn classify_color(c: Color) -> String {
    match c {
        Color::Red | Color::Green => "warm",
        Color::Blue => "cool",
    }
}

fn classify_opt(o: Option<Int>) -> String {
    match o {
        Option::Some(0 | 1) => "zero-or-one",
        Option::Some(_) => "some",
        Option::None => "none",
    }
}

fn classify_opt_bool(o: Option<Bool>) -> Int {
    match o {
        Option::Some(true | false) => 1,
        Option::None => 2,
    }
}

fn classify_result(r: Result<Bool, Int>) -> String {
    match r {
        Result::Ok(true | false) => "ok",
        Result::Err(0 | 1) => "err-small",
        Result::Err(_) => "err",
    }
}

fn classify_outer(o: Outer) -> String {
    match o {
        Outer::Wrap(Inner::A(0 | 1)) => "a-small",
        Outer::Wrap(Inner::A(_)) | Outer::Wrap(Inner::B(_)) => "payload",
        Outer::Wrap(Inner::C) | Outer::Empty => "empty",
    }
}

fn classify_pair(p: Pair) -> String {
    match p {
        Pair::P(0 | 1, 2 | 3) => "hit",
        Pair::P(_, _) => "miss",
        Pair::Q => "q",
    }
}

fn guarded_or(n: Int) -> String {
    match n {
        1 | 2 if n == 2 => "two",
        1 | 2 => "one-or-two",
        _ => "other",
    }
}

fn wildcard_or(n: Int) -> String {
    match n {
        1 | _ => "catch",
    }
}

fn main() {
    for n in [-2, 0, 2, 10, 12, 5] {
        println("int {} -> {}", n, classify_int(n))
    }
    for s in ["yes", "n", "", "maybe"] {
        println("str '{}' -> {}", s, classify_string(s))
    }
    println("bool {} {}", classify_bool(true), classify_bool(false))
    println("color {} {} {}", classify_color(Color::Red),
        classify_color(Color::Green), classify_color(Color::Blue))
    println("opt {} {} {}",
        classify_opt(Option::Some(1)),
        classify_opt(Option::Some(5)),
        classify_opt(Option::None))
    println("opt-bool {} {}",
        classify_opt_bool(Option::Some(true)),
        classify_opt_bool(Option::None))
    let r1: Result<Bool, Int> = Result::Ok(false)
    let r2: Result<Bool, Int> = Result::Err(1)
    let r3: Result<Bool, Int> = Result::Err(9)
    println("result {} {} {}", classify_result(r1), classify_result(r2), classify_result(r3))
    let outers: Array<Outer> = [
        Outer::Wrap(Inner::A(1)),
        Outer::Wrap(Inner::A(5)),
        Outer::Wrap(Inner::B(9)),
        Outer::Wrap(Inner::C),
        Outer::Empty,
    ]
    for o in outers {
        println("outer {}", classify_outer(o))
    }
    println("pair {} {} {} {}",
        classify_pair(Pair::P(1, 2)),
        classify_pair(Pair::P(0, 3)),
        classify_pair(Pair::P(2, 2)),
        classify_pair(Pair::Q))
    println("guarded-or {} {} {}",
        guarded_or(1), guarded_or(2), guarded_or(3))
    println("wildcard-or {} {}", wildcard_or(1), wildcard_or(9))
}
