// if let: pattern-matching conditional with bindings scoped to the then-block.
enum Shape {
    Circle(Int),
    Rect(Int, Int),
    Point,
}

enum Inner {
    A(Int),
    B(Int),
    C,
}

enum Outer {
    Wrap(Inner),
    Empty,
}

struct Boxed {
    opt: Option<Int>,
}

fn describe(o: Option<Int>) -> String {
    if let Option::Some(v) = o {
        "some:" + str(v)
    } else {
        "none"
    }
}

fn classify(n: Int) -> String {
    if let 0 = n {
        "zero"
    } else if let 1 | 2 = n {
        "small"
    } else if let -1 = n {
        "minus-one"
    } else if n > 100 {
        "big"
    } else {
        "other"
    }
}

fn early(o: Option<Int>) -> Int {
    if let Option::Some(v) = o {
        if v > 10 {
            return v
        }
        return v + 1
    }
    0
}

fn try_body(o: Option<Int>) -> Option<Int> {
    if let Option::Some(v) = o {
        let w = Option::Some(v + 1)?
        Option::Some(w * 10)
    } else {
        Option::Some(-1)
    }
}

fn eval_once(v: Int) -> Option<Int> {
    println("eval {}", v)
    Option::Some(v)
}

fn mixed(o: Option<Int>, flag: Bool) -> Int {
    if let Option::Some(v) = o {
        v
    } else if flag {
        10
    } else if let Option::Some(w) = Option::Some(2) {
        w
    } else {
        0
    }
}

fn main() {
    println("{} {}", describe(Option::Some(42)), describe(Option::None))
    // if let is an expression: both branches must agree in type.
    let a: Int = if let Option::Some(v) = Option::Some(7) { v + 1 } else { 0 }
    println("a={}", a)
    let none: Option<Int> = Option::None
    let b = if let Option::Some(v) = none { v } else { 99 }
    println("b={}", b)
    // if let as a call argument.
    println("arg={}", if let Option::Some(v) = Option::Some(5) { v * 3 } else { 0 })
    // Result::Ok / Result::Err with else if let.
    let ok: Result<Int, String> = Result::Ok(5)
    let err: Result<Int, String> = Result::Err("boom")
    for r in [ok, err] {
        if let Result::Ok(v) = r {
            println("ok {}", v)
        } else if let Result::Err(e) = r {
            println("err {}", e)
        } else {
            println("never")
        }
    }
    // Enum payloads: multi-field and nested patterns.
    let rect = Shape::Rect(3, 4)
    if let Shape::Rect(w, h) = rect {
        println("rect {}x{}", w, h)
    } else {
        println("not rect")
    }
    if let Shape::Circle(r) = rect {
        println("circle {}", r)
    } else {
        println("not circle")
    }
    let o1: Outer = Outer::Wrap(Inner::A(3))
    let o2: Outer = Outer::Wrap(Inner::B(4))
    let o3: Outer = Outer::Wrap(Inner::C)
    let o4: Outer = Outer::Empty
    for o in [o1, o2, o3, o4] {
        if let Outer::Wrap(Inner::A(v)) = o {
            println("wrap-a {}", v)
        } else if let Outer::Wrap(Inner::B(v)) = o {
            println("wrap-b {}", v)
        } else if let Outer::Wrap(Inner::C) = o {
            println("wrap-c")
        } else if let Outer::Empty = o {
            println("empty")
        }
    }
    // Literal patterns: Int, negative Int, Bool, String, or-pattern.
    if let 10 = 10 {
        println("ten")
    }
    if let -5 = 0 - 5 {
        println("minus-five")
    }
    if let true = 1 < 2 {
        println("true")
    }
    if let "yes" | "y" = "y" {
        println("affirmative")
    }
    for n in [0, 1, 2, 11,-1, 200] {
        println("classify {} -> {}", n, classify(n))
    }
    // Or-pattern nested inside an enum payload.
    let one: Option<Int> = Option::Some(1)
    let two: Option<Int> = Option::Some(2)
    let three: Option<Int> = Option::Some(3)
    for o in [one, two, three, none] {
        if let Option::Some(0 | 1 | 2) = o {
            println("small-payload")
        } else if let Option::Some(v) = o {
            println("payload {}", v)
        } else {
            println("no payload")
        }
    }
    // Irrefutable binding and wildcard patterns are allowed.
    if let x = 41 {
        println("irrefutable {}", x + 1)
    }
    if let _ = 7 {
        println("wildcard")
    }
    // Shadowing: the binding is scoped to the then-block only.
    let x = 1
    if let Option::Some(x) = Option::Some(99) {
        println("shadowed {}", x)
    }
    println("outer {}", x)
    // No-else statement form; the body is skipped on a mismatch.
    if let Option::Some(v) = Option::Some(3) {
        println("bound {}", v)
    }
    if let Option::Some(v) = none {
        println("unexpected {}", v)
    }
    // Value semantics: an aggregate binding escapes by clone.
    let arr = [1, 2, 3]
    let opt_arr: Option<Array<Int>> = Option::Some(arr)
    var taken: Array<Int> = []
    if let Option::Some(items) = opt_arr {
        taken = items
    }
    taken.push(4)
    println("arr={} taken={}", arr, taken)
    // Nested if let.
    let outer: Option<Option<Int>> = Option::Some(Option::Some(8))
    if let Option::Some(inner) = outer {
        if let Option::Some(v) = inner {
            println("nested {}", v)
        }
    }
    // Struct field as scrutinee.
    let boxed = Boxed { opt: Option::Some(12) }
    if let Option::Some(v) = boxed.opt {
        println("field {}", v)
    }
    // return and ? inside the then-block.
    println("early {} {} {}", early(Option::Some(20)), early(Option::Some(4)), early(Option::None))
    println("try {} {} {}", try_body(Option::Some(3)), try_body(Option::None), try_body(Option::Some(0)))
    // if let inside a loop: continue targets the while loop.
    var hits = 0
    var i = 0
    while i < 6 {
        let cur: Option<Int> = if i % 2 == 0 { Option::Some(i) } else { Option::None }
        i += 1
        if let Option::Some(v) = cur {
            if v == 4 {
                continue
            }
            hits += v
        }
    }
    println("hits={}", hits)
    // The scrutinee is evaluated exactly once, before the then-block.
    let once = if let Option::Some(v) = eval_once(6) { v + 1 } else { 0 }
    println("once={}", once)
    if let Option::Some(v) = eval_once(7) {
        println("once body {}", v)
    }
    // Mixed else if / else if let chains.
    println("mixed {} {} {}", mixed(Option::Some(1), false), mixed(none, true), mixed(none, false))
}
