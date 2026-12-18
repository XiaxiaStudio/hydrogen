fn show<T>(x: T) -> String { str(x) }

fn main() -> Int {
    println("{}", show(5))
    println("{}", show("hi"))
    println("{}", show( [1, 2]))
    println("{}", show(|x: Int| x + 1))
    0
}
