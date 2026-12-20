fn double(x: Int) -> Int { x * 2 }
fn add(a: Int, b: Int) -> Int { a + b }
fn identity<T>(x: T) -> T { x }

fn make_adder(n: Int) -> fn (Int) -> Int {
        |x| x + n
}

fn compose<A, B, C>(f: fn (A) -> B, g: fn (B) -> C) -> fn (A) -> C {
        |x| g(f(x))
}

fn apply_twice<T>(x: T, f: fn (T) -> T) -> T {
    f(f(x))
}

fn main() -> Int {
    let inc = make_adder(1)
    let times2 = make_adder(0)
    println("inc={} times2={}", inc(5), times2(5))
    let f = compose(|x: Int| x + 1, |x: Int| x * 2)
    println("compose={}", f(10))
    let arr = [1, 2, 3, 4]
    println("map fn={} filter={}", arr.map(double), arr.filter(|x| x > 2))
    println("apply={}", apply_twice(3, |x| x * x))
    let id: fn (Int) -> Int = identity
    println("id={}", id(99))
    let counter = || {
        var c = 0
        c += 1
        c
    }
    println("counter={} {}", counter(), counter())
    var outer = 10
    let read_outer = || outer
    outer = 20
    println("captured={} outer={}", read_outer(), outer)
    let nested = || {
        let g = |x: Int| x + 1
        g(4)
    }
    println("nested={}", nested())
    println("add={}", add(2, 3))
    0
}
