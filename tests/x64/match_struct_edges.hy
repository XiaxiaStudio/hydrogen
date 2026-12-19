// Struct pattern edge cases: nested/generic/empty structs, rest `..`, type
// alias pattern names, guards, or-patterns with struct alternatives, binding
// order, enum payloads, if let/while let and single scrutinee evaluation.

struct Point { x: Int, y: Int }
struct Rect { tl: Point, br: Point }
struct Empty {}
struct Tagged<T> { tag: String, value: T }
struct Wrap<T> { inner: T }
enum Shape { O(Point), T(Point, Point), N }
type P2 = Point

struct Origin { x: Int, y: Int }

fn nested(r: Rect) -> String {
    match r {
        Rect { tl: Point { x:..0, y: 0 }, br: Point { x,.. } } => "edge " + str(x),
        Rect { tl: Point { x: ax, y: ay }, br: Point { x: bx, y: by } } if ax == bx => "column " + str(ax) + "," + str(ay) + "," + str(by),
        Rect { br: Point { x: 0, y }, tl } => "br-x0 " + str(y) + "," + str(tl.x),
        Rect { tl,.. } => "tl " + str(tl.x) + "," + str(tl.y),
    }
}

fn alias_pattern(p: P2) -> String {
    match p {
        P2 { x: 0, y } => "y " + str(y),
        P2 { x,.. } => "x " + str(x),
    }
}

fn origin_pattern(p: Origin) -> String {
    match p {
        Origin { x: 0, y } => "x0:" + str(y),
        Origin { y: 0, x } => "y0:" + str(x),
        Origin { y, x } => "xy:" + str(x) + ":" + str(y),
    }
}

fn tagged(t: Tagged<Int>) -> String {
    match t {
        Tagged { tag: "a", value } => "a:" + str(value),
        Tagged { tag, value: 0 } => "zero:" + str(tag),
        Tagged { tag, value } if value > 10 => "big:" + str(tag) + ":" + str(value),
        Tagged { value,.. } => "v:" + str(value),
    }
}

fn shape(s: Shape) -> String {
    match s {
        Shape::O(Point { x: 0, y: 0 }) | Shape::T(Point { x: 0, y: 0 }, _) => "origin",
        Shape::O(Point { x, y: 0 }) => "x-axis " + str(x),
        Shape::O(Point { x, y }) => "o " + str(x) + "," + str(y),
        Shape::T(_, Point { y:..0,.. }) => "low",
        Shape::T(a, b) => "t " + str(a.x) + "," + str(b.y),
        Shape::N => "none",
    }
}

fn empty_match(e: Empty) -> Int {
    match e {
        Empty {} => 7,
    }
}

fn guard_order(p: Point, strict: Bool) -> String {
    match p {
        Point { x, y } if strict && x < y => "lt",
        Point { x,.. } if x > 0 => "pos",
        Point {.. } => "rest",
    }
}

fn iflet_struct(p: Point) -> String {
    if let Point { x: 1..=3, y } = p {
        "mid " + str(y)
    } else if let Point { y: 0, x } = p {
        "y0 " + str(x)
    } else {
        "other"
    }
}

fn while_struct(ps: Array<Point>) -> Int {
    var i = 0
    var sum = 0
    while let Point { x: 0, y } = ps[i] {
        sum += y
        i += 1
        if i >= ps.len() {
            break
        }
    }
    sum
}

fn wrap_point(p: Point) -> Wrap<Point> { Wrap { inner: p } }

fn make_point(x: Int) -> Point {
    println("  make {}", x)
    Point { x: x, y: 0 }
}

fn main() {
    let rects = [
        Rect { tl: Point { x: -1, y: 0 }, br: Point { x: 5, y: 5 } },
        Rect { tl: Point { x: 2, y: 3 }, br: Point { x: 2, y: 9 } },
        Rect { tl: Point { x: 7, y: 1 }, br: Point { x: 0, y: 4 } },
        Rect { tl: Point { x: 4, y: 6 }, br: Point { x: 8, y: 2 } },
    ]
    for r in rects {
        println("nested -> {}", nested(r))
    }
    for p in [Point { x: 0, y: 5 }, Point { x: 3, y: 0 }, Point { x: 4, y: 6 }] {
        println("alias -> {}", alias_pattern(p))
    }
    for p in [Origin { x: 0, y: 5 }, Origin { x: 3, y: 0 }, Origin { x: 4, y: 6 }] {
        println("origin -> {}", origin_pattern(p))
    }
    println("tagged: {}", tagged(Tagged { tag: "a", value: 1 }))
    println("tagged: {}", tagged(Tagged { tag: "b", value: 0 }))
    println("tagged: {}", tagged(Tagged { tag: "c", value: 12 }))
    println("tagged: {}", tagged(Tagged { tag: "d", value: 3 }))
    let shapes = [
        Shape::O(Point { x: 0, y: 0 }),
        Shape::T(Point { x: 0, y: 0 }, Point { x: 9, y: 9 }),
        Shape::O(Point { x: 4, y: 0 }),
        Shape::O(Point { x: 4, y: 5 }),
        Shape::T(Point { x: 1, y: 1 }, Point { x: 3, y: -2 }),
        Shape::T(Point { x: 1, y: 1 }, Point { x: 3, y: 2 }),
        Shape::N,
    ]
    for s in shapes {
        println("shape -> {}", shape(s))
    }
    println("empty: {}", empty_match(Empty {}))
    println("guarded: {} {} {} {}", guard_order(Point { x: 1, y: 2 }, true),
        guard_order(Point { x: 2, y: 1 }, false), guard_order(Point { x: 1, y: 2 }, false),
        guard_order(Point { x: -1, y: 2 }, false))
    for p in [Point { x: 2, y: 9 }, Point { x: 9, y: 0 }, Point { x: 9, y: 9 }] {
        println("iflet -> {}", iflet_struct(p))
    }
    let trail = [Point { x: 0, y: 1 }, Point { x: 0, y: 2 }, Point { x: 5, y: 3 }, Point { x: 0, y: 4 }]
    let trail2 = [Point { x: 0, y: 10 }, Point { x: 0, y: 20 }]
    let trail3 = [Point { x: 5, y: 30 }, Point { x: 0, y: 40 }]
    println("while: {} {} {}", while_struct(trail), while_struct(trail2), while_struct(trail3))
    let w = wrap_point(Point { x: 2, y: 3 })
    match w {
        Wrap { inner: Point { x, y } } => println("wrap: {},{}", x, y),
    }
    println("scrutinee: {} {}", match make_point(0) {
            Point { x: 0, y: 0 } => "origin",
            Point {.. } => "other",
        }, match make_point(1) {
            Point { x: 0, y: 0 } => "origin",
            Point {.. } => "other",
        })
}
