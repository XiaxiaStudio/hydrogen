struct Point {
    x: Int,
    y: Int,
}

impl Point {
    fn apply(self, f: fn (Int) -> Int) -> Int {
        f(self.x)
    }
}

fn main() {
    let p = Point { x: 3, y: 4 }
    println("{}", p.apply(|v| v * 2))
}
