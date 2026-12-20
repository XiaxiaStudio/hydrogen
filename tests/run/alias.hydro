type P = Point
type IBox = Box<Int>
    type MaybeInt = Option<Int>

    struct Point { x: Int, y: Int }
struct Box<T> { value: T }

impl Point {
    fn make(x: Int, y: Int) -> Point { Point { x: x, y: y } }
}

fn main() -> Int {
    let p: P = Point { x: 1, y: 2 }
    let b: IBox = Box { value: 5 }
    let o: MaybeInt = Option::Some(7)
    println("{} {} {}", p, b.value, o)
    0
}
