struct Point { x: Float, y: Float }

enum Shape {
    Circle(Float),
    Rect(Float, Float),
}

fn area(s: Shape) -> Float {
    match s {
        Shape::Circle(r) => PI * r * r,
        Shape::Rect(w, h) => w * h,
    }
}

fn parse_div(a: String, b: String) -> Result<Int, String> {
    let x = a.parse_int().unwrap_or(0)
    if b.parse_int().unwrap_or(0) == 0 {
        return Result::Err("division by zero")
    }
    Result::Ok(x / b.parse_int().unwrap_or(1))
}

fn main() {
    println("area = {}", area(Shape::Circle(2.0)))
    match parse_div("12", "3") {
        Result::Ok(v) => println("ok = {}", v),
        Result::Err(e) => println("error = {}", e),
    }
}
