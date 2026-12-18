fn main() -> Int {
    var fns: Array<fn () -> Int> = []
    for i in 0..4 {
        fns.push(|| i * 10)
    }
    for f in fns {
        print("{} ", f())
    }
    println()
    var m = Map { "inc": |x: Int| x + 1 }
    println("mapfn={}", m["inc"](5))
    let make = |n: Int| {
        let k = n
            |x: Int| x + k
    }
    let add5 = make(5)
    println("make={}", add5(7))
    0
}
