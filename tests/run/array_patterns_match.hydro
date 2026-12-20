struct Point {
    x: Int,
    y: Int,
}

enum Shape {
    Circle(Int),
    Rect(Int, Int),
    Empty,
}

fn describe(xs: Array<Int>) -> String {
    match xs {
        [] => "empty",
        [x] => format("one:{}", x),
        [x, y] if x == y => format("pair-equal:{}", x),
        [x, y] => format("pair:{}:{}", x, y),
        [first,..rest] => format("many:{}:{}:{}", first, rest.len(), rest),
    }
}

fn main() {
    println("{}", describe( []))
    println("{}", describe( [7]))
    println("{}", describe( [3, 3]))
    println("{}", describe( [3, 4]))
    println("{}", describe( [1, 2, 3, 4]))
    let xs = [10, 20, 30, 40]
    let a = match xs {
        [first,..rest] => first * 100 + rest.len(),
        _ => -1,
    }
    println("{}", a)
    let b = match xs {
        [..init, last] => init.len() * 100 + last,
        _ => -1,
    }
    println("{}", b)
    let c = match xs {
        [a,.., z] => a * 100 + z,
        _ => -1,
    }
    println("{}", c)
    let d = match xs {
        [..all] => all.len(),
    }
    println("{}", d)
    let e = match xs {
        [..] => "any",
    }
    println("{}", e)
    let f = match [1, 2, 3] {
        [1 | 2, 2..=3, x] => x,
        [..] => 0,
    }
    println("{}", f)
    let p = Point { x: 5, y: 6 }
    let g = match p {
        Point { x: 5, y } => y,
        Point {.. } => 0,
    }
    println("{}", g)
    let h = match [Point { x: 1, y: 2 }, Point { x: 3, y: 4 }] {
        [Point { x: 1, y },..rest] => y + rest.len(),
        _ => 0,
    }
    println("{}", h)
    let shape = Shape::Rect(4, 5)
    let i = match shape {
        Shape::Rect(w, h) => w * h,
        Shape::Circle(r) => r,
        Shape::Empty => 0,
    }
    println("{}", i)
    let j = match [Shape::Circle(2), Shape::Empty] {
        [Shape::Circle(r), Shape::Empty] => r,
        _ => -1,
    }
    println("{}", j)
    let k = match [ [1, 2], [3], [4, 5, 6]] {
        [ [a, b], [c],..more] => a + b + c + more.len(),
        _ => -1,
    }
    println("{}", k)
    let l = match Option::Some( [8, 9, 10]) {
        Option::Some( [first,..tail]) => first + tail.len(),
        _ => -1,
    }
    println("{}", l)
    let res: Result<Array<Int>, String> = Result::Ok( [1, 2])
    let m = match res {
        Result::Ok( [x, y]) => x + y,
        Result::Ok(_) => 0,
        Result::Err(_) => -1,
    }
    println("{}", m)
    let n = match [1, 2, 3] {
        [..] => 7,
    }
    println("{}", n)
}
