struct Point { x: Int, y: Float }
struct Pair { a: Int, b: String }
enum Shape { Dot, Circle(Float), Rect(Int, Int), Named(String, Bool) }
fn noop() {}

fn main() -> Int {
    let p = Point { x: 1, y: 2.5 }
    let q = Pair { a: -3, b: "hi" }
    println("{} {}", p, q)
    println("{} {} {} {}", Shape::Dot, Shape::Circle(1.5), Shape::Rect(2, 3), Shape::Named("x", true))
    let oi: Option<Int> = Option::Some(5)
    let on: Option<Float> = Option::None
    let rs: Result<String, Int> = Result::Ok("ok")
    let ri: Result<String, Int> = Result::Err(7)
    println("{} {} {} {}", oi, on, rs, ri)
    println("{} {} {}", [1, 2, 3], [1.5, 2.5], ["a", "b"])
    println("{} {}", [true, false], [p, Point { x: 2, y: 0.5 }])
    let oo: Array<Option<Int>> = [Option::Some(1), Option::None]
    println("{} {}", [ [1, 2], [3]], oo)
    let oo2: Option<Option<Int>> = Option::Some(Option::Some(3))
    let rn: Result<Int, String> = Result::Ok(9)
    let re: Result<Int, String> = Result::Err("bad")
    let inner: Result<Result<Int, String>, Int> = Result::Ok(Result::Err("inner"))
    println("{} {} {} {} {}", oo2, rn, re, inner, oo2.unwrap())
    let u = noop()
    println("{} {}", u, str(p))
    println("{}", str(Shape::Rect(1, 2)))
    println("{} {}", str( [Option::Some(1), Option::None]), format("{} {}", p, [1, 2]))
    let f = "{} {} {} {}"
    let oo3: Array<Option<Int>> = [Option::Some(3), Option::None]
    println(f, p, Shape::Circle(2.25), oo3, 0.1 + 0.2)
    println("{} {}", min(1.5, 2.5), max(1.5, 2.5))
    0
}
