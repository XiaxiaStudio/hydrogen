import "lib.hy"

fn use_point() -> Point {
    let p = make_point(1, 2)
    let q: Point = Point { x: 3, y: 4 }
    match p {
        Point { x, y } => q,
    }
}

fn use_color() -> Color { Color::Green }

fn use_shape<S: Shape>(s: S) -> Int { s.area() }

fn count_up() -> Count { 1 }
