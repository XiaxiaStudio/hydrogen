struct Box<T> { value: T }
struct Pair<A, B> { a: A, b: B }

impl <T> Box<T> {
    fn none<U>(self) -> Option<U> {
        Option::None
    }
    fn pair_none<U>(self) -> Pair<T, Option<U>> {
        Pair { a: self.value, b: Option::None }
    }
    fn make_pair<U>(x: T) -> Pair<T, Option<U>> {
        Pair { a: x, b: Option::None }
    }
}

fn main() -> Int {
    let b = Box { value: 1 }
    let o: Option<String> = b.none()
    println("{}", o)
    let p: Pair<Int, Option<String>> = b.pair_none()
    println("{} {}", p.a, p.b)
    let p2: Pair<Int, Option<String>> = Box::make_pair(7)
    println("{} {}", p2.a, p2.b)
    0
}
