fn main() {
    let fns = [1, 2, 3]
    let f: fn (Int) -> Int = fns.reduce(
        |x: Int| x,
        |acc, x| |y: Int| acc(y) + x
    )
    println("{}", f(10))
}
