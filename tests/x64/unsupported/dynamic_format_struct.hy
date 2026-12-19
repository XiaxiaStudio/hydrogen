struct Point {
    x: Int,
    y: Int,
}

fn main() {
    let f = "x={}"
    let p = Point { x: 1, y: 2 }
    println(f, p)
}
