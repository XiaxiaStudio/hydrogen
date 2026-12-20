const ORIGIN: Int = 0

type Count = Int

struct Point { x: Int, y: Int }

enum Color { Red, Green }

trait Shape {
    fn area(self) -> Int;
}

impl Point {
    fn new(x: Int, y: Int) -> Point { Point { x: x, y: y } }
    fn sum(self) -> Int { self.x + self.y }
}

impl Shape for Point {
    fn area(self) -> Int { self.x * self.y }
}

fn make_point(x: Int, y: Int) -> Point { Point { x: x, y: y } }

fn color_of(p: Point) -> Color {
    if p.x > 0 {
        Color::Red
    } else {
        Color::Green
    }
}
