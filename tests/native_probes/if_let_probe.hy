// Probe: `if let` semantics — pattern bindings scoped to the then-block,
// else/else-if-let, expression usage, value semantics, nested patterns.
enum Shape {
    Circle(Int),
    Rect(Int, Int),
    Point,
}

fn classify(n: Int) -> String {
    if let 0 = n {
        "zero"
    } else if let 1 | 2 = n {
        "small"
    } else if let -1 = n {
        "minus-one"
    } else {
        "other"
    }
}

fn find_rect(s: Shape) -> Int {
    if let Shape::Rect(w, h) = s {
        return w * h
    }
    0 - 1
}

fn main() {
    let some: Option<Int> = Option::Some(42)
    let none: Option<Int> = Option::None
    if let Option::Some(v) = some {
        println("some {}", v)
    } else {
        println("none")
    }
    if let Option::Some(v) = none {
        println("unexpected {}", v)
    } else {
        println("none")
    }
    let a = if let Option::Some(v) = some { v + 1 } else { 0 }
    let b = if let Option::Some(v) = none { v } else { 7 }
    println("expr {} {}", a, b)

    let ok: Result<Int, String> = Result::Ok(3)
    let err: Result<Int, String> = Result::Err("bad")
    if let Result::Ok(v) = ok {
        println("ok {}", v)
    } else if let Result::Err(e) = ok {
        println("err {}", e)
    }
    if let Result::Ok(v) = err {
        println("ok {}", v)
    } else if let Result::Err(e) = err {
        println("err {}", e)
    }

    if let Shape::Rect(w, h) = Shape::Rect(3, 4) {
        println("rect {} {}", w, h)
    }
    if let Shape::Circle(r) = Shape::Circle(5) {
        println("circle {}", r)
    } else {
        println("not circle")
    }
    let o: Option<Shape> = Option::Some(Shape::Rect(6, 7))
    if let Option::Some(Shape::Rect(w, h)) = o {
        println("nested rect {}", w * h)
    }

    for n in [0, 2, 11,-1] {
        println("{} -> {}", n, classify(n))
    }
    if let "yes" | "y" = "y" {
        println("affirmative")
    }
    if let true = 1 < 2 {
        println("bool true")
    }
    println("area {}", find_rect(Shape::Rect(5, 6)))

    let x = 1
    if let Option::Some(x) = some {
        println("shadow {}", x)
    }
    println("outer {}", x)

    // Aggregate binding is cloned when it escapes the then-block.
    let arr = [1, 2]
    let opt: Option<Array<Int>> = Option::Some(arr)
    var copy: Array<Int> = []
    if let Option::Some(items) = opt {
        copy = items
    }
    copy.push(3)
    println("arr={} copy={}", arr, copy)
}
