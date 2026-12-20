trait Show {
    fn show(self) -> String
}

enum Shape {
    Circle(Float),
    Rect(Float, Float),
}

impl Shape {
    fn area(self) -> Float {
        match self {
            Shape::Circle(r) => PI * r * r,
            Shape::Rect(w, h) => w * h,
        }
    }
}

impl Show for Shape {
    fn show(self) -> String {
        match self {
            Shape::Circle(r) => format("Circle({})", r),
            Shape::Rect(w, h) => format("Rect({}, {})", w, h),
        }
    }
}

fn report<T: Show>(value: T) -> String {
    value.show()
}

fn main() {
    let shapes = [Shape::Circle(2.0), Shape::Rect(3.0, 4.0)]
    for s in shapes {
        println("{} area={}", report(s), s.area())
    }
}
