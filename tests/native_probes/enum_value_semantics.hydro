// 探针：枚举值语义（带负载枚举赋值独立、方法 self、match 解构、枚举数组）
enum Shape { Circle(Int), Rect(Int, Int), Empty }

impl Shape {
    fn kind(self) -> String {
        match self {
            Shape::Circle(_) => "circle",
            Shape::Rect(_, _) => "rect",
            Shape::Empty => "empty",
        }
    }
    fn area(self) -> Int {
        match self {
            Shape::Circle(r) => r * r,
            Shape::Rect(w, h) => w * h,
            Shape::Empty => 0,
        }
    }
}

fn main() {
    let a: Shape = Shape::Rect(2, 3)
    let b = a
    println("{} {} {}", a.kind(), b.kind(), a.area())
    var shapes = [Shape::Circle(2), Shape::Empty]
    let c = shapes[0]
    println("{} {}", c.kind(), shapes[1].kind())
    match a {
        Shape::Circle(r) => println("circle {}", r),
        Shape::Rect(w, h) => println("rect {} {}", w, h),
        Shape::Empty => println("empty"),
    }
}
