trait Show { fn show(self) -> String }

struct Point { x: Int }
impl Show for Point {
    fn show(self) -> String { "P(" + str(self.x) + ")" }
}

struct Pair<A, B> { a: A, b: B }
struct Box<T> { value: T }

impl <T> Box<T> {
    fn get(self) -> T { self.value }
    fn map<U>(self, f: fn (T) -> U) -> Box<U> {
        Box { value: f(self.value) }
    }
    fn pair_with<V>(self, other: V) -> Pair<T, V> {
        Pair { a: self.value, b: other }
    }
    fn make_pair<U>(a: T, b: U) -> Pair<T, U> {
        Pair { a: a, b: b }
    }
    fn show_with<U: Show>(self, other: U) -> String {
        other.show()
    }
    fn make(x: T) -> Box<T> {
        Box { value: x }
    }
}

fn main() -> Int {
    let b = Box { value: 21 }
    let b2 = b.map(|x| x * 2)
    println("map={}", b2.get())
    let p = b.pair_with("hi")
    println("pair={} {} {}", p, p.a, p.b)
    let p2 = Box::make_pair(1, "x")
    println("static={} {} {}", p2, p2.a, p2.b)
    let p3: Pair<Int, String> = Box::make_pair(7, "y")
    println("static_expected={}", p3)
    let b3 = b.map(|x| str(x) + "!")
    println("map_str={}", b3.get())
    let b4 = Box::make(Point { x: 9 })
    println("show={} {}", b4.get().show(), b.show_with(Point { x: 3 }))
    let b5 = Box::make( [1, 2, 3])
    println("b5={}", b5.get())
    let f: fn (Int) -> String = |x| "v" + str(x)
    println("map_fn={}", b.map(f).get())
    0
}
