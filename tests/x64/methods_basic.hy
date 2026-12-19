// Inherent instance/associated methods on structs and enums: receiver value
// semantics, chaining, closures as parameters and return values, methods
// taking many arguments (stack-passed) and methods calling other methods.

struct Bag { items: Array<Int> }
struct Point { x: Int, y: Int }
enum Shape {
    Circle(Float),
    Rect(Float, Float),
    Dot,
}

impl Bag {
    fn total(self) -> Int {
        var t = 0
        for x in self.items {
            t += x
        }
        t
    }
    fn add(self, v: Int) -> Bag {
        var b = self
        b.items.push(v)
        b
    }
    fn add_many(self, vs: Array<Int>) -> Bag {
        var b = self
        for v in vs {
            b.items.push(v)
        }
        b
    }
    fn same(self) -> Bag { self }
    fn clone_plus(self, v: Int) -> Bag { self.add(v).add(v + 1) }
    fn describe(self) -> String { "Bag(" + str(self.items) + ")" }
    fn tag(self) -> String { "bag" }
    fn to_fn(self) -> fn () -> Int {|| self.total() }
    fn pick(self, f: fn (Bag) -> Int) -> Int { f(self) }
    fn apply(self, f: fn (Int) -> Int) -> Int { f(self.total()) }
    fn total_then(self, f: fn (Int) -> String) -> String { f(self.total()) }
}

impl Point {
    fn sum(self) -> Int { self.x + self.y }
    fn origin() -> Point { Point { x: 0, y: 0 } }
    fn scaled(self, k: Int) -> Point { Point { x: self.x * k, y: self.y * k } }
    fn shifted(self, dx: Int, dy: Int) -> Point { Point { x: self.x + dx, y: self.y + dy } }
    fn with_x(self, x: Int) -> Point { Point { x: x, y: self.y } }
    fn corner() -> Point { Point { x: 1, y: 1 } }
    fn from_pair(v: Pair) -> Point { Point { x: v.a, y: v.b } }
    fn to_pair(self) -> Pair { Pair { a: self.x, b: self.y } }
    fn dist2(self) -> Int { self.x * self.x + self.y * self.y }
    fn mix(self, a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Float, i: Float, s: String, arr: Array<Int>) -> String {
        format("{} {} {} {} {} {} {} {} {} {} {} {}", self.x + self.y, a, b, c, d, e, f, g, h, i, s, arr)
    }
}

struct Pair { a: Int, b: Int }

impl Shape {
    fn area(self) -> Float {
        match self {
            Shape::Circle(r) => PI * r * r,
            Shape::Rect(w, h) => w * h,
            Shape::Dot => 0.0,
        }
    }
    fn label(self) -> String {
        match self {
            Shape::Circle(_) => "circle",
            Shape::Rect(_, _) => "rect",
            Shape::Dot => "dot",
        }
    }
    fn dot() -> Shape { Shape::Dot }
    fn square(s: Float) -> Shape { Shape::Rect(s, s) }
}

impl Pair {
    fn swap(self) -> Pair { Pair { a: self.b, b: self.a } }
    fn sum(self) -> Int { self.a + self.b }
}

trait Triple {
    fn three(self) -> Int
}
impl Triple for Int {
    fn three(self) -> Int { self * 3 }
}
impl Triple for Pair {
    fn three(self) -> Int { self.sum() * 3 }
}

fn main() {
    let b = Bag { items: [1, 2, 3] }
    println("{}", b.total())
    let b2 = b.add(4)
    println("{} {} {}", b, b.total(), b2)
    let b3 = b.add_many( [10, 20])
    println("{} {}", b, b3)
    println("{}", b.same())
    let b4 = b.clone_plus(5)
    println("{} {}", b, b4)
    println("{}", b.describe())
    println("{}", b.tag())
    let f = b.to_fn()
    println("{}", f())
    println("{}", b.pick(|x| x.total() * 2))
    println("{}", b.total_then(|t| "total=" + str(t)))
    let p = Point { x: 3, y: 4 }
    println("{} {}", p.sum(), p.dist2())
    println("{} {}", Point::origin().sum(), Point::corner().sum())
    let q = p.scaled(2)
    println("{} {}", q.x, q.y)
    let r = p.shifted(10, 20).with_x(5)
    println("{} {} {}", r.x, r.y, r.sum())
    println("{}", Point::from_pair(Pair { a: 7, b: 8 }))
    let pr = p.to_pair()
    println("{} {} {}", pr, pr.sum(), pr.swap())
    println("{}", p.mix(1, 2, 3, 4, 5, 6, 7, 1.5, 2.5, "x", [9]))
    let c = Shape::Circle(2.0)
    let rect = Shape::Rect(3.0, 4.0)
    let dot = Shape::Dot
    println("{} {} {}", c.area(), rect.area(), dot.area())
    println("{} {} {}", c.label(), rect.label(), dot.label())
    println("{} {}", Shape::dot().label(), Shape::square(2.0).area())
    println("{} {}", (5).three(), pr.three())
    println("{}", b.apply(|t| t * 10))
}
