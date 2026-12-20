// 变量：let 不可变，var 可变（局部变量在函数/块内）
fn vars() {
    let x = 10
    var y: Int = 20
    y += x
}

// 函数；返回类型省略时为 Unit
fn add(a: Int, b: Int) -> Int { a + b }

// 结构体与方法
struct Point { x: Float, y: Float }

impl Point {
    fn dist(self, other: Point) -> Float {
        let dx = self.x - other.x
        let dy = self.y - other.y
        (dx * dx + dy * dy).sqrt()
    }
    fn origin() -> Point { Point { x: 0.0, y: 0.0 } } // 静态方法
}

// 枚举与模式匹配
fn describe(o: Option<Int>) -> String {
    match o {
        Option::Some(v) => format("some {}", v),
        Option::None => "none",
    }
}

// 泛型、trait 与约束
trait Show { fn show(self) -> String }

impl Show for Point {
    fn show(self) -> String { format("({}, {})", self.x, self.y) }
}

impl Show for Int {
    fn show(self) -> String { str(self) }
}

fn print_twice<T: Show>(v: T) -> String {
    v.show() + " / " + v.show()
}

// 闭包与高阶函数
fn apply<T, U>(x: T, f: fn (T) -> U) -> U { f(x) }

fn main() {
    let p = Point { x: 3.0, y: 4.0 }
    println("{} {}", p.show(), p.dist(Point::origin()))
    println("{}", apply(21, |x| x * 2))
    let arr = [1, 2, 3, 4]
    println("{}", arr.filter(|n| n % 2 == 0).map(|n| n * n))
    println("{}", print_twice(42))
    let o: Option<Int> = Option::Some(7)
    println("{}", describe(o))
}
