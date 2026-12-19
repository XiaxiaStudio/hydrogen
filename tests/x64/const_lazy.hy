const MARK: Int = mark()
const A: Int = B * 3 + later()
const B: Int = 2
const TWOPI: Float = PI * 2.0
const ORIGIN: Point = Point { x: 1, y: 2.5 }
const NUMS: Array<Int> = [1, 2, 3]

struct Point { x: Int, y: Float }

fn later() -> Int { 4 }

fn mark() -> Int {
    println("init MARK")
    7
}

fn main() -> Int {
    println("start")
    println("a={} b={} mark={} {}", A, B, MARK, later())
    println("again mark={} a={}", MARK, A)
    println("twopi={} origin={} nums={}", TWOPI, ORIGIN, NUMS)
    let o = ORIGIN
    let n = NUMS
    println("{} {} {}", o.x, n[1], ORIGIN.y)
    0
}
