// W0 pure-language runtime: strings, arrays, format, math, parse, structs,
// closures, generics, Map, Option/Result.  Everything except write/exit/alloc
// is the shared x64 runtime; the expected output equals the Linux x64 output.
struct Point {
    x: Int,
    y: Int,
}

fn add(a: Int, b: Int) -> Int {
    a + b
}

fn make_adder(n: Int) -> fn (Int) -> Int {
        |x| x + n
}

fn apply_twice(f: fn (Int) -> Int, x: Int) -> Int {
    f(f(x))
}

fn first<T>(xs: Array<T>) -> T {
    xs[0]
}

fn main() {
    // Strings and format.
    let s = "  Hello, Windows!  "
    println("[{}]", s.trim())
    println("{} {} {}", s.trim().to_upper(), s.trim().to_lower(), s.contains("Win"))
    println("{} {} {}", "hello".len(), "abc" + "def", "a,b,c".split(",").len())
    println("{} {} {}", "abc".repeat(3), "banana".replace("na", "NA"), "xyz" [1])
    println("{} {} {}", "left", 42, format("{}-{}", "a", 1))

    // Arrays and higher-order methods.
    var a = [3, 1, 2]
    a.push(4)
    a.sort()
    println("{} {} {}", a, a.len(), a[0])
    let doubled = a.map(|x| x * 2)
    let evens = a.filter(|x| x % 2 == 0)
    println("{} {}", doubled, evens)

    // Math and parse.
    println("{} {} {} {}", sqrt(2.0), floor(1.9), ceil(1.1), pow(2.0, 10.0))
    println("{} {}", "42".parse_int(), "3.5".parse_float())
    println("{} {}", "  -17  ".parse_int(), "nope".parse_int())

    // Structs, closures, generics.
    let p = Point { x: 3, y: 4 }
    println("{} {} {}", p.x, p.y, p)
    let add5 = make_adder(5)
    println("{} {}", add5(10), apply_twice(add5, 1))
    println("{}", first( ["a", "b", "c"]))

    // Map, Option, Result.
    let m: Map<String, Int> = Map { "one": 1, "two": 2 }
    println("{} {} {}", m.len(), m["one"], m.contains_key("two"))
    let o: Option<Int> = Option::Some(9)
    println("{}", o.unwrap())
    let r: Result<Int, String> = Result::Ok(7)
    match r {
        Result::Ok(v) => println("ok={}", v),
        Result::Err(e) => println("err={}", e),
    }
    println("{}", add(20, 22))
}
