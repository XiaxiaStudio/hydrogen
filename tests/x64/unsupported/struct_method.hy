struct Point {
    x: Int,
    y: Int,
}

impl Point {
    fn sum(self) -> Int { self.x + self.y }
}

fn main() {
    let p = Point { x: 1, y: 2 }
    println("{}", p.sum())
}
