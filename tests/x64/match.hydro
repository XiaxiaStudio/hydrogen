// match expressions over Bool/Int/String literals, wildcard/binding patterns,
// arm evaluation order, side effects, block arms, shadowing and aggregate
// result values.
struct Point { x: Int, y: Int }

fn classify(n: Int) -> String {
    match n {
        0 => "zero",
        1 => "one",
        2 => "two",
        _ => "many",
    }
}

fn side(tag: String, v: Int) -> Int {
    println("side {}", tag)
    v
}

fn early(x: Int) -> Int {
    match x {
        0 => { return 5 },
        1 => { return 6 },
        _ => 3,
    }
}

fn loopmatch() -> Int {
    var i = 0
    var sum = 0
    while i < 10 {
        match i {
            3 => {
                i += 1
                continue
            },
            7 => { break },
            _ => sum += i,
        }
        i += 1
    }
    sum
}

fn main() {
    println("{} {} {} {}", classify(0), classify(1), classify(2), classify(7))

    let b1 = match true { true => 1, false => 2 }
    let b2 = match false { true => 1, false => 2 }
    println("{} {}", b1, b2)

    let s1 = match "abc" { "abc" => 10, "def" => 20, _ => 30 }
    let s2 = match "def" { "abc" => 10, "def" => 20, _ => 30 }
    let s3 = match "xyz" { "abc" => 10, "def" => 20, _ => 30 }
    println("{} {} {}", s1, s2, s3)

    let neg = match -5 {-5 => "neg5", _ => "other" }
    let zero = match 0 {-5 => "neg5", 0 => "zero", _ => "other" }
    println("{} {}", neg, zero)

    let bind = match 42 { 0 => 0, v => v + 1 }
    let negbind = match -3 { n => n * 2 }
    println("{} {}", bind, negbind)

    let blockarm = match 3 {
        0 => 0,
        n => {
            let t = n + 1
            t * 2
        },
    }
    println("{}", blockarm)

    let order = match side("a", 1) {
        1 => side("b", 10),
        _ => side("c", 20),
    }
    let other = match side("d", 2) {
        1 => side("e", 10),
        _ => side("f", 20),
    }
    println("{} {}", order, other)

    let shadow = 5
    let shadow2 = match shadow {
        0 => 0,
        shadow => shadow + 100,
    }
    println("{} {}", shadow, shadow2)

    let mf = match true { true => 1.5, false => 2.5 }
    let mf2 = match 1.5 { x => x * 2.0 }
    println("{} {}", mf == 1.5, mf2 == 3.0)

    let mp = match true {
        true => Point { x: 8, y: 9 },
        false => Point { x: 0, y: 0 },
    }
    println("{} {}", mp.x, mp.y)

    var arr = [1, 2, 3]
    let sum = match arr {
        x => x[0] + x[1] + x[2],
    }
    let pt = match (Point { x: 3, y: 4 }) {
        p => p.x * p.y,
    }
    println("{} {}", sum, pt)

    var total = 0
    for i in 0..5 {
        total += match i {
            0 => 1,
            1 => 10,
            2 => 100,
            _ => 1000,
        }
    }
    println("{}", total)

    let nested_blocks = match 1 {
        1 => {
            let a = match 2 { 2 => 20, _ => 0 }
            a + 2
        },
        _ => 0,
    }
    println("{}", nested_blocks)

    let as_stmt = match 7 {
        7 => println("seven"),
        _ => println("other"),
    }
    println("{} {} {}", early(0), early(1), early(2))
    println("{}", loopmatch())
    println("done")
}
