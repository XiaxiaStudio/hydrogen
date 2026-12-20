enum Opt2<T> { Val(T), Nil }
impl <T> Opt2<T> {
    fn none() -> Opt2<T> { Opt2::Nil }
    fn wrap(x: T) -> Opt2<T> { Opt2::Val(x) }
}
fn main() {
    let a: Opt2<Int> = Opt2::none()
    let b = Opt2::wrap(5)
    let c: Opt2<String> = Opt2::wrap("hi")
    println("{} {} {}", a, b, c)
    println("{}", match b { Opt2::Val(x) => x, Opt2::Nil => -1 })
}
