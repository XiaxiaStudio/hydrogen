// Struct patterns: shorthand and renamed fields, nested patterns, `..` rest,
// or-patterns, guards, enum payloads, generic and empty structs, if let/while
// let, wildcard-free exhaustiveness, value semantics and struct equality.

struct Point { x: Int, y: Int }
struct Line { a: Point, b: Point }
struct Empty {}
struct Boxed<T> { value: T }
struct Holder { items: Array<Int>, origin: Point }

enum Shape {
    Pt(Point),
    Pair(Point, Point),
    Empty,
}

fn describe(p: Point) -> String {
    match p {
        Point { x: 0, y: 0 } => "origin",
        Point { x: 0, y } => "on-y " + str(y),
        Point { y: 0, x } => "on-x " + str(x),
        Point { x, y } if x == y => "diag " + str(x),
        Point { x,.. } => "point " + str(x) + "," + str(p.y),
    }
}

// Nine cells of {x < 0, x == 0, x > 0} times {y < 0, y == 0, y > 0}; ranges
// and literals on both fields make this exhaustive without a wildcard.
fn quadrant(p: Point) -> Int {
    match p {
        Point { x: 1.., y: 1.. } => 1,
        Point { x:..0, y: 1.. } => 2,
        Point { x:..0, y: 0 } => 3,
        Point { x:..0, y:..0 } => 4,
        Point { x: 0, y: 1.. } => 5,
        Point { x: 0, y: 0 } => 6,
        Point { x: 0, y:..0 } => 7,
        Point { x: 1.., y: 0 } => 8,
        Point { x: 1.., y:..0 } => 9,
    }
}

fn nested(l: Line) -> String {
    match l {
        Line { a: Point { x: 0, y: ay }, b: Point { x: bx, y: 0 } } => "both " + str(ay) + "," + str(bx),
        Line { a: Point { y: 0,.. }, b } => "a-x " + str(b.x),
        Line { b: Point { x: 0,.. }, a } => "b-y " + str(a.y),
        Line {.. } => "other",
    }
}

fn shapes(s: Shape) -> String {
    match s {
        Shape::Pt(Point { x: 0..=9, y }) => "pt-small " + str(y),
        Shape::Pt(Point { x,.. }) => "pt-big " + str(x),
        Shape::Pair(Point { x: 0,.. }, b) => "pair-zero " + str(b.x),
        Shape::Pair(a, Point { y: 0,.. }) => "pair-y0 " + str(a.y),
        Shape::Pair(a, b) => "pair " + str(a.x) + "," + str(b.y),
        Shape::Empty => "empty",
    }
}

fn shape_or(s: Shape) -> String {
    match s {
        Shape::Empty | Shape::Pt(Point { x: 0, y: 0 }) => "zero-or-empty",
        Shape::Pt(Point {.. }) => "pt",
        Shape::Pair(Point { x: 0,.. }, _) | Shape::Pair(_, Point { y: 0,.. }) => "pair-axis",
        Shape::Pair(_, _) => "pair",
    }
}

fn boxed(b: Boxed<Int>) -> String {
    match b {
        Boxed { value: 0..=9 } => "small",
        Boxed { value: v } => "big " + str(v),
    }
}

fn empty_struct(e: Empty) -> Int {
    match e {
        Empty {} => 1,
    }
}

fn flag_point(p: Point, strict: Bool) -> String {
    match p {
        Point { x, y } if strict && x == y => "strict-diag",
        Point { x,.. } if x > 0 => "positive",
        Point {.. } => "rest",
    }
}

fn iflet_struct(p: Point) -> String {
    if let Point { x: 0, y } = p {
        "y " + str(y)
    } else if let Point { y: 0, x } = p {
        "x " + str(x)
    } else {
        "none"
    }
}

fn while_struct(pts: Array<Point>) -> Int {
    var i = 0
    var sum = 0
    while let Point { x: 0, y } = pts[i] {
        sum += y
        i += 1
        if i >= pts.len() {
            break
        }
    }
    sum
}

fn make_point(x: Int) -> Point {
    println("  make {}", x)
    Point { x: x, y: 0 }
}

fn main() {
    let samples = [Point { x: 0, y: 0 }, Point { x: 0, y: 5 }, Point { x: 7, y: 0 }, Point { x: 3, y: 3 }, Point { x: 3, y: 4 }]
    for p in samples {
        println("describe ({},{}) -> {}", p.x, p.y, describe(p))
    }
    println("quadrant {} {} {} {} {} {} {} {} {}",
        quadrant(Point { x: 1, y: 1 }),
        quadrant(Point { x: -1, y: 1 }),
        quadrant(Point { x: -1, y: 0 }),
        quadrant(Point { x: -1, y: -1 }),
        quadrant(Point { x: 0, y: 1 }),
        quadrant(Point { x: 0, y: 0 }),
        quadrant(Point { x: 0, y: -1 }),
        quadrant(Point { x: 1, y: 0 }),
        quadrant(Point { x: 1, y: -1 }))
    let l1 = Line { a: Point { x: 0, y: 5 }, b: Point { x: 7, y: 0 } }
    let l2 = Line { a: Point { x: 0, y: 5 }, b: Point { x: 7, y: 11 } }
    let l3 = Line { a: Point { x: 1, y: 0 }, b: Point { x: 7, y: 11 } }
    let l4 = Line { a: Point { x: 1, y: 2 }, b: Point { x: 0, y: 11 } }
    for l in [l1, l2, l3, l4] {
        println("nested -> {}", nested(l))
    }
    let shape_in = [Shape::Pt(Point { x: 3, y: 4 }), Shape::Pt(Point { x: 99, y: 4 }), Shape::Pair(Point { x: 0, y: 5 }, Point { x: 7, y: 8 }), Shape::Pair(Point { x: 1, y: 5 }, Point { x: 7, y: 0 }), Shape::Pair(Point { x: 1, y: 2 }, Point { x: 7, y: 8 }), Shape::Empty]
    for s in shape_in {
        println("shape -> {}", shapes(s))
    }
    let or_in = [Shape::Empty, Shape::Pt(Point { x: 0, y: 0 }), Shape::Pt(Point { x: 3, y: 4 }), Shape::Pair(Point { x: 0, y: 5 }, Point { x: 7, y: 8 }), Shape::Pair(Point { x: 1, y: 5 }, Point { x: 7, y: 0 }), Shape::Pair(Point { x: 1, y: 5 }, Point { x: 7, y: 8 })]
    for s in or_in {
        println("shape-or -> {}", shape_or(s))
    }
    println("boxed {} {}", boxed(Boxed { value: 4 }), boxed(Boxed { value: 40 }))
    println("empty {}", empty_struct(Empty {}))
    let g1 = flag_point(Point { x: 3, y: 3 }, true)
    let g2 = flag_point(Point { x: 3, y: 4 }, true)
    let g3 = flag_point(Point { x: 3, y: 4 }, false)
    let g4 = flag_point(Point { x: -3, y: 4 }, false)
    println("guarded {} {} {} {}", g1, g2, g3, g4)
    for p in [Point { x: 0, y: 5 }, Point { x: 0, y: 0 }, Point { x: 7, y: 0 }, Point { x: 7, y: 8 }] {
        println("iflet ({},{}) -> {}", p.x, p.y, iflet_struct(p))
    }
    let trail = [Point { x: 0, y: 1 }, Point { x: 0, y: 2 }, Point { x: 5, y: 3 }, Point { x: 0, y: 4 }]
    let trail2 = [Point { x: 0, y: 10 }, Point { x: 0, y: 20 }]
    let trail3 = [Point { x: 5, y: 30 }, Point { x: 0, y: 40 }]
    println("while {} {} {}", while_struct(trail), while_struct(trail2), while_struct(trail3))
    let a = Point { x: 1, y: 2 }
    let b = Point { x: 1, y: 2 }
    let c = Point { x: 2, y: 1 }
    println("eq {} {} {}", a == b, a == c, b != c)
    let h = Holder { items: [1, 2, 3], origin: Point { x: 4, y: 5 } }
    var copied: Array<Int> = []
    match h {
        Holder { items, origin: Point { x,.. } } => {
            copied = items
            println("inside items {} x {}", items, x)
        },
    }
    copied.push(4)
    println("after items={} copied={} x={}", h.items, copied, h.origin.x)
    println("scrutinee -> {} {}", match make_point(0) { Point { x: 0, y: 0 } => "origin", Point {.. } => "other" }, match make_point(1) { Point { x: 0, y: 0 } => "origin", Point {.. } => "other" })
}
