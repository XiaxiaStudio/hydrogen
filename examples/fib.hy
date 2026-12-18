fn fib(n: Int) -> Int {
    if n <= 1 { n } else { fib(n - 1) + fib(n - 2) }
}

fn fib_iter(n: Int) -> Int {
    var a = 0
    var b = 1
    for i in 0..n {
        let next = a + b
        a = b
        b = next
    }
    a
}

fn main() {
    for i in 0..=10 {
        println("fib({}) = {} (iter {})", i, fib(i), fib_iter(i))
    }
}
