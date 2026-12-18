type P = Point
type IBox = Box<Int>
    struct Point { x: Int, y: Int }
struct Box<T> { value: T }
impl <T> Box<T> {
    fn make(x: T) -> Box<T> { Box { value: x } }
}
impl Point {
    fn make(x: Int, y: Int) -> Point { Point { x: x, y: y } }
}
fn main() -> Int {
    let p = P { x: 1, y: 2 }
    let b = IBox { value: 5 }
    let p2 = P::make(3, 4)
    let b2 = IBox::make(7)
    println("{} {} {} {}", p, b.value, p2, b2.value)
    0
}
