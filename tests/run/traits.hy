trait Show {
    fn show(self) -> String
}

trait Add {
    fn add(self, n: Int) -> Int
}

struct Point { x: Int, y: Int }

impl Show for Point {
    fn show(self) -> String {
        format("Point({}, {})", self.x, self.y)
    }
}

impl Add for Point {
    fn add(self, n: Int) -> Int {
        self.x + self.y + n
    }
}

impl Show for Int {
    fn show(self) -> String {
        "Int:" + str(self)
    }
}

impl Add for Int {
    fn add(self, n: Int) -> Int {
        self + n
    }
}

struct Box<T> { value: T }

impl <T: Show> Show for Box<T> {
    fn show(self) -> String {
        "Box(" + self.value.show() + ")"
    }
}

fn show_twice<T: Show>(v: T) -> String {
    v.show() + " / " + v.show()
}

fn add_twice<T: Add>(v: T, n: Int) -> Int {
    v.add(n) + v.add(n)
}

fn show_box<T: Show>(b: Box<T>) -> String {
    b.show()
}

fn main() -> Int {
    let p = Point { x: 1, y: 2 }
    println("{}", show_twice(p))
    println("{}", show_twice(42))
    println("{}", add_twice(p, 5))
    println("{}", add_twice(10, 5))
    println("{}", p.show())
    println("{}", (42).show())
    let b = Box { value: p }
    println("{}", b.show())
    println("{}", show_twice(b))
    println("{}", show_box(Box { value: 7 }))
    0
}
