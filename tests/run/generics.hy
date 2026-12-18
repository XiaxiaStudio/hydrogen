fn identity<T>(x: T) -> T { x }

fn empty_array<T>() -> Array<T> { [] }

struct Box<T> { value: T }

impl <T> Box<T> {
    fn get(self) -> T { self.value }
    fn set(self, v: T) -> Box<T> { Box { value: v } }
    fn new(v: T) -> Box<T> { Box { value: v } }
}

enum Shape {
    Circle(Float),
    Rect(Float, Float),
    Point,
}

impl Shape {
    fn area(self) -> Float {
        match self {
            Shape::Circle(r) => PI * r * r,
            Shape::Rect(w, h) => w * h,
            Shape::Point => 0.0,
        }
    }
}

fn describe(n: Int) -> String {
    match n {
        0 => "zero",
        1 => "one",
        _ => "many",
    }
}

fn first_plus(arr: Array<Int>) -> Option<Int> {
    let x = arr.first()?
    Option::Some(x + 1)
}

fn nested(o: Option<Option<Int>>) -> Int {
    match o {
        Option::Some(Option::Some(x)) => x,
        Option::Some(Option::None) => -1,
        Option::None => -2,
    }
}

fn main() -> Int {
    println("identity={} {}", identity(5), identity("hi"))
    let e: Array<Int> = empty_array()
    println("empty={} len={}", e, e.len())
    let b = Box { value: 42 }
    println("box={} get={}", b, b.get())
    let b2: Box<Int> = Box::new(7)
    println("b2={} get={}", b2, b2.get())
    let b3 = b.set(99)
    println("b3={}", b3.get())
    let c = Shape::Circle(2.0)
    let r = Shape::Rect(3.0, 4.0)
    let p = Shape::Point
    println("areas={} {} {}", c.area(), r.area(), p.area())
    println("descriptions={} {} {}", describe(0), describe(1), describe(2))
    println("first_plus={} {}", first_plus( [10, 20]), first_plus( []))
    println("nested={} {} {}", nested(Option::Some(Option::Some(9))),
        nested(Option::Some(Option::None)), nested(Option::None))
    let arr = [1, 2, 3, 4]
    let doubled = arr.map(|x| x * 2)
    let evens = arr.filter(|x| x % 2 == 0)
    let sum = arr.reduce(0, |acc, x| acc + x)
    println("map={} filter={} reduce={} any={} all={} find={}",
        doubled, evens, sum, arr.any(|x| x > 3), arr.all(|x| x > 0), arr.find(|x| x == 3))
    let add: fn (Int, Int) -> Int = |a, b| a + b
    println("lambda={} {}", add(3, 4), (|x: Int| x * x)(5))
    0
}
