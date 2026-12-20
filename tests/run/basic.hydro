struct Point { x: Float, y: Float }

fn dist(a: Point, b: Point) -> Float {
    let dx = a.x - b.x
    let dy = a.y - b.y
    (dx * dx + dy * dy).sqrt()
}

fn add(a: Int, b: Int) -> Int { a + b }

fn fib(n: Int) -> Int {
    if n <= 1 { n } else { fib(n - 1) + fib(n - 2) }
}

fn main() -> Int {
    println("add={}", add(2, 3))
    println("fib={}", fib(10))
    var sum = 0
    for i in 1..=10 { sum += i }
    println("sum={}", sum)
    let arr = [1, 2, 3]
    println("len={} arr={} at={}", len(arr), arr, arr[1])
    var a2 = [1, 2, 3]
    a2.push(4)
    println("a2={} pop={}", a2, a2.pop())
    let m = Map { "a": 1, "b": 2 }
    println("m a={} b={}", m["a"], m["b"])
    let p = Point { x: 3.0, y: 4.0 }
    println("p={} dist={}", p, dist(p, Point { x: 0.0, y: 0.0 }))
    0
}
