enum Shape {
    Circle(Int),
    Rect(Int, Int),
    Empty,
}

fn check(tag: String, ok: Bool) -> Bool {
    println("guard:{}", tag)
    ok
}

fn classify(n: Int) -> String {
    match n {
        0 | 1 => "tiny",
        v if v < 0 => "neg",
        v if v % 2 == 0 => "even",
        _ => "odd",
    }
}

fn main() {
    println("{} {} {} {} {}", classify(0), classify(1), classify(-4), classify(6), classify(7))
    let c = Shape::Circle(2)
    let r = Shape::Rect(1, 3)
    let e = Shape::Empty
    match c {
        Shape::Circle(0 | 2) => println("circle hit"),
        _ => println("circle miss"),
    }
    match r {
        Shape::Rect(1 | 2, 3 | 4) => println("rect hit"),
        _ => println("rect miss"),
    }
    match e {
        Shape::Empty => println("empty"),
        _ => println("bad"),
    }
    let a: Option<Int> = Option::Some(12)
    let b: Option<Int> = Option::Some(3)
    let d: Option<Int> = Option::None
    while true {
        match a {
            Option::Some(v) if check("a", v > 10) => println("a big {}", v),
            _ => println("a other"),
        }
        match b {
            Option::Some(v) if check("b", v > 10) => println("b big {}", v),
            Option::Some(v) => println("b small {}", v),
            Option::None => println("b none"),
        }
        match d {
            Option::Some(v) => println("d some {}", v),
            Option::None => println("d none"),
        }
        break
    }
}
