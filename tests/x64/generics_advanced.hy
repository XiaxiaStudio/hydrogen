// Generic functions: monomorphization per concrete type-argument set,
// recursion, generic-calling-generic, closures/lambdas inside generic
// functions, aggregate/`?` payloads and function values.

struct Box<T> { value: T }
struct Pair<A, B> { a: A, b: B }

enum Either<A, B> { Left(A), Right(B) }

fn id<T>(x: T) -> T { x }

fn repeat<T>(x: T, n: Int) -> Array<T> {
    if n <= 0 {
        []
    } else {
        var a = repeat(x, n - 1)
        a.push(x)
        a
    }
}

fn count<T>(xs: Array<T>) -> Int {
    if xs.len() == 0 {
        0
    } else {
        1 + count(xs.slice(1, xs.len()))
    }
}

fn first_or<T>(xs: Array<T>, d: T) -> T {
    match xs.first() {
        Option::Some(v) => v,
        Option::None => d,
    }
}

fn inc_first<T>(xs: Array<T>) -> Option<T> {
    let x = xs.first()?
    Option::Some(x)
}

fn ok_or<T>(xs: Array<T>, msg: String) -> Result<T, String> {
    match xs.first() {
        Option::Some(v) => Result::Ok(v),
        Option::None => Result::Err(msg),
    }
}

fn make_some<T>(x: T) -> Option<T> { Option::Some(x) }
fn make_none<T>() -> Option<T> { Option::None }

fn apply_twice<T>(x: T, f: fn (T) -> T) -> T { f(f(x)) }

fn make_keeper<T>(x: T) -> fn () -> T {|| x }

fn with_local<T>(x: T) -> String {
    let show = |y: T| "[" + str(y) + "]"
    show(x) + str(x)
}

fn map_all<T>(xs: Array<T>, f: fn (T) -> T) -> Array<T> { xs.map(f) }

fn fold<T, U>(xs: Array<T>, init: U, f: fn (U, T) -> U) -> U { xs.reduce(init, f) }

fn total_len<T>(rows: Array<Array<T>>) -> Int {
    var n = 0
    for r in rows {
        n += r.len()
    }
    n
}

fn pair_up<A, B>(a: A, b: B) -> Pair<A, B> { Pair { a: a, b: b } }

fn flip<A, B>(p: Pair<A, B>) -> Pair<B, A> { Pair { a: p.b, b: p.a } }

fn show_either<A, B>(e: Either<A, B>) -> String {
    match e {
        Either::Left(a) => "L:" + str(a),
        Either::Right(b) => "R:" + str(b),
    }
}

fn ignore<T>(x: T) -> Int { 1 }

fn fail<T>() -> T { panic("generic fail") }

fn main() {
    println("{} {} {}", id(5), id("hi"), id( [1, 2]))
    println("{}", id(true))
    println("{}", id(Box { value: 3 }))
    println("{}", repeat(7, 4))
    println("{}", repeat("ab", 3))
    println("{}", repeat( [1, 2], 2))
    println("{}", count( [1, 2, 3, 4]))
    println("{}", count( ["a", "b"]))
    println("{} {}", first_or( [1, 2], 9), first_or( [], 9))
    println("{} {}", first_or( ["a"], "z"), first_or( [], "z"))
    println("{}", inc_first( [5, 6]))
    println("{}", ok_or( [3], "nope"))
    let empty: Array<Int> = []
    println("{}", ok_or(empty, "nope"))
    println("{}", make_some( [1, 2]))
    let n: Option<String> = make_none()
    println("{}", n)
    println("{}", apply_twice(2, |x| x + 10))
    println("{}", apply_twice("ab", |s| s + "!"))
    let k: fn () -> Int = make_keeper(7)
    println("{}", k())
    let ks: fn () -> String = make_keeper("hey")
    println("{}", ks())
    println("{}", with_local(5))
    println("{}", with_local("q"))
    println("{}", map_all( [1, 2, 3], |x| x * 3))
    println("{}", map_all( ["a", "b"], |s| s + "!"))
    println("{}", fold( [1, 2, 3], 0, |acc, x| acc + x))
    println("{}", fold( ["a", "bb"], "", |acc, s| acc + s))
    println("{}", total_len( [ [1, 2], [3], []]))
    println("{}", total_len( [ ["a"], ["b", "c"]]))
    println("{}", pair_up(1, "one"))
    println("{}", flip(pair_up(1, "one")))
    let e: Either<Int, String> = Either::Left(3)
    let e2: Either<Int, String> = Either::Right("right")
    println("{} {}", show_either(e), show_either(e2))
    let empty_e: Either<Int, String> = Either::Left(0)
    println("{}", show_either(empty_e))
    println("{}", ignore(5))
    println("{}", ignore("s"))
    println("{}", ignore( [1, 2]))
    let f: fn (Int) -> Int = id
    println("{}", f(42))
    let g = |x: Int| x * 2
    println("{}", apply_twice(3, g))
}
