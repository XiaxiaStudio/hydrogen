struct Phantom<T> {}

impl <T> Phantom<T> {
    fn make() -> Phantom<T> { Phantom {} }
    fn tag(self) -> String { "phantom" }
}

struct Pair<A, B> { a: A, b: B }

fn pair<A, B>(a: A, b: B) -> Pair<A, B> {
    Pair { a: a, b: b }
}

fn id<T>(x: T) -> T { x }

fn apply<T, U>(x: T, f: fn (T) -> U) -> U {
    f(x)
}

fn compose<A, B, C>(f: fn (A) -> B, g: fn (B) -> C) -> fn (A) -> C {
        |x| g(f(x))
}

fn use_pair() -> Int {
    let p = pair(1, "hello")
    p.a + p.b.len()
}

fn main() -> Int {
    let ph: Phantom<Int> = Phantom::make()
    println("{} {}", ph.tag(), ph == Phantom::make())
    let p = pair(1, "x")
    println("{} {} {}", p, p.a, p.b)
    println("use_pair={}", use_pair())
    println("apply={} {}", apply(5, |x| x + 1), apply(5, id))
    let f = compose(|x: Int| x + 1, |x: Int| x * 2)
    println("compose={}", f(10))
    let g: fn (Int) -> Int = id
    println("g={}", g(42))
    0
}
