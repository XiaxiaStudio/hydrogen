struct Point {
    x: Int,
    y: Int,
}

enum Kind {
    A(Int),
    B,
}

struct Wrap {
    items: Set<Point>,
}

const DEFAULTS: Set<Int> = Set { 5, 6 }

fn has_point(s: Set<Point>, p: Point) -> Bool {
    s.contains(p)
}

fn total(s: Set<Int>) -> Int {
    var sum = 0
    for v in s.values() {
        sum += v
    }
    sum
}

fn main() {
    // Float elements follow Map key equality: +0.0 == -0.0, NaN != NaN.
    var f: Set<Float> = Set { 0.0, 1.5 }
    println("{} {} {}", f.contains(-0.0), f.insert(-0.0), f.len())
    let nan = 0.0 / 0.0
    var fset: Set<Float> = Set {}
    println("nan {} {}", fset.insert(nan), fset.contains(nan))
    println("nan2 {} {}", fset.insert(nan), fset.len())
    // Bool and String elements.
    var b = Set { true, false, true }
    println("{} {} {} {}", b, b.len(), b.contains(false), b.values())
    var names = Set { "b", "a", "b" }
    names.insert("c")
    println("{} {} {}", names, names.len(), names.contains("a"))
    // Struct elements: structural equality, insertion clones the element.
    var p = Point { x: 1, y: 2 }
    var points: Set<Point> = Set {}
    println("ins {} {}", points.insert(p), points.insert(Point { x: 1, y: 2 }))
    p.x = 99
    println("{} {} {}", points, points.contains(Point { x: 1, y: 2 }),
        points.contains(Point { x: 99, y: 2 }))
    println("has {}", has_point(points, Point { x: 1, y: 2 }))
    let vals = points.values()
    println("vals {}", vals)
    // Enum and Option elements.
    var kinds: Set<Kind> = Set { Kind::A(1), Kind::B, Kind::A(1), Kind::A(2) }
    println("{} {} {}", kinds, kinds.len(), kinds.contains(Kind::A(2)))
    var opts: Set<Option<Int>> = Set { Option::Some(1), Option::None, Option::Some(1) }
    println("{} {}", opts, opts.len())
    // Nested aggregates as elements.
    var arrays = Set { [1, 2], [1, 2], [3] }
    println("{} {}", arrays, arrays.len())
    var maps = Set { Map { "a": 1 }, Map { "a": 1 }, Map { "b": 2 } }
    println("{} {}", maps, maps.len())
    // Generic elements and const sets (reads clone the value).
    println("{} {}", total(DEFAULTS), total(Set { 1, 2, 3 }))
    let copy = DEFAULTS
    var mut = copy
    mut.insert(9)
    println("const {} copy {}", DEFAULTS, mut)
    let gp = Wrap { items: Set { Point { x: 1, y: 1 }, Point { x: 2, y: 2 } } }
    println("wrap {} {}", gp, gp.items.len())
}
