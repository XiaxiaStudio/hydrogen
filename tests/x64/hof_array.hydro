struct Pair {
    a: Int,
    b: Int,
}

enum Shape {
    Dot,
    Line(Int),
    Rect(Int, Int),
}

fn dbl(x: Int) -> Int { x * 2 }
fn is_even(x: Int) -> Bool { x % 2 == 0 }
fn add_pair(acc: Pair, p: Pair) -> Pair { Pair { a: acc.a + p.a, b: acc.b + p.b } }

fn main() {
    // Empty arrays: map/filter produce empty arrays, reduce returns the
    // initial value, any=false, all=true, find=None.
    let e: Array<Int> = []
    println("{} {} {} {} {} {}", e.map(|x| x + 1), e.filter(|x| x > 0), e.reduce(7, |a, x| a + x), e.any(|x| x > 0), e.all(|x| x > 0), e.find(|x| x > 0))

    // Closures and named functions, captures, element order.
    let k = 10
    let a = [1, 2, 3, 4, 5]
    println("{} {}", a.map(dbl), a.map(|x| x + k))
    println("{} {}", a.filter(is_even), a.filter(|x| x > k - 8))
    println("{}", a.reduce(0, |acc, x| acc * 10 + x))
    println("{} {}", a.any(|x| x == 5), a.all(|x| x < 5))
    println("{} {}", a.find(|x| x > 2), a.find(|x| x > 99))

    // Float elements and accumulators.
    let f = [1.5, 2.5, 3.5]
    println("{}", f.map(|x| x * 2.0))
    println("{}", f.filter(|x| x > 2.0))
    println("{}", f.reduce(0.0, |acc, x| acc + x))
    println("{} {}", f.any(|x| x > 3.0), f.all(|x| x > 0.0))
    println("{}", f.find(|x| x > 2.0).unwrap())

    // Aggregate elements keep value semantics: results are independent copies.
    var rows = [ [1, 2], [3]]
    var m = rows.map(|r| r)
    m[0].push(99)
    println("rows={} m={}", rows, m)
    var filt = rows.filter(|r| r.len() > 1)
    filt[0].push(77)
    println("rows={} filt={}", rows, filt)
    var fnd = rows.find(|r| r.len() == 1).unwrap()
    fnd.push(55)
    println("rows={} fnd={}", rows, fnd)
    let built = a.reduce( [0], |acc, x| {
            var n = acc
            n.push(x * x)
            n
        })
    println("built={}", built)

    // Nested higher-order calls.
    let nested = [ [1, 2], [3, 4]].map(|r| r.map(|x| x + 1))
    println("nested={}", nested)
    let flat = [ [1, 2], [3, 4]].reduce(0, |acc, r| acc + r.reduce(0, |s, x| s + x))
    println("flat={}", flat)

    // any/all short-circuit: the closure stops being called as soon as the
    // result is decided.
    let sc = [1, 2, 3, 4]
    let r1 = sc.any(|x| {
            println("any {}", x)
            x == 2
        })
    let r2 = sc.all(|x| {
            println("all {}", x)
            x < 3
        })
    println("{} {}", r1, r2)

    // Structs and enums as elements and results.
    let ps = [Pair { a: 1, b: 2 }, Pair { a: 3, b: 4 }]
    let mapped = ps.map(|p| Pair { a: p.a * 10, b: p.b + 1 })
    println("{} {}", mapped, ps)
    println("{}", ps.reduce(Pair { a: 0, b: 0 }, add_pair))
    let sh = [Shape::Dot, Shape::Line(3), Shape::Rect(1, 2)]
    let shape_val = |s: Shape| -> Int {
        match s {
            Shape::Dot => 0,
            Shape::Line(v) => v,
            Shape::Rect(x, y) => x + y,
        }
    }
    println("{} {}", sh.map(shape_val), sh.filter(|s| shape_val(s) > 2))

    // Strings.
    let ss = ["a", "bb", "ccc"]
    println("{} {}", ss.map(|s| s + "!"), ss.filter(|s| s.len() > 1))
    println("{}", ss.reduce("", |acc, s| acc + s))
    println("{}", ss.find(|s| s.len() == 2))

    // Bool elements.
    let flags = [true, false, true]
    println("{} {} {} {} {}", flags.map(|b| !b), flags.filter(|b| b), flags.any(|b| b), flags.all(|b| b), flags.find(|b| !b))

    // map producing function values.
    let make = |n: Int| |x: Int| x + n
    let fns = [1, 2, 3].map(make)
    println("{} {} {}", fns[0](10), fns[1](10), fns[2](10))
}
