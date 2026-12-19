import "lib.hy"
import "extra.hy"

fn main() {
    let p: Point = make_point(ORIGIN, 2)
    let q = Point { x: 1, y: 2 }
    let c: Color = color_of(p)
    let e: Color = Color::Green
    println("{} {}", p.sum(), q.x)
    match c {
        Color::Red => println("red"),
        Color::Green => println("green"),
    }
    println("{}", e)
    let s = use_shape(p)
    let t = use_point()
    println("{} {}", s, t.y)
}
