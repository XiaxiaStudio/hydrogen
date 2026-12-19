// Struct declarations, literals (order-independent field binding), field
// reads/writes, nested structs, array/String fields, equality and generic
// data structs (value semantics cloning is covered by struct_clone.hy).
struct Point { x: Int, y: Int }
struct Empty {}
struct Mixed {
    flag: Bool,
    name: String,
    f: Float,
    nums: Array<Int>,
    p: Point,
}
struct Box<T> { value: T }

fn make_point(x: Int, y: Int) -> Point {
    // Field order in the literal is intentionally independent of the
    // declaration order; evaluation order follows the literal.
    Point { y: y, x: x }
}

fn tail_point(x: Int) -> Point {
    Point { x: x, y: x * 2 }
}

fn sum_point(p: Point) -> Int {
    p.x + p.y
}

fn main() {
    var p = Point { x: 1, y: 2 }
    println("{} {}", p.x, p.y)
    let q = Point { y: 10, x: 20 }
    println("{} {}", q.x, q.y)
    let mp = make_point(3, 4)
    let tp = tail_point(5)
    println("{} {} {} {} {}", mp.x, mp.y, sum_point(mp), tp.x, tp.y)
    p.x = 5
    p.y += 7
    println("{} {}", p.x, p.y)
    println("{} {}", p == Point { x: 5, y: 9 }, p == q)
    p = Point { x: 11, y: 12 }
    println("{} {} {}", p.x, p.y, p == Point { x: 11, y: 12 })
    let e1 = Empty {}
    let e2 = Empty {}
    println("{} {}", e1 == e2, e1 == Empty {})

    var m = Mixed {
        flag: true,
        name: "first",
        f: 1.5,
        nums: [1, 2, 3],
        p: Point { x: 7, y: 8 },
    }
    println("{} {} {} {} {}", m.flag, m.name, m.f == 1.5, m.nums[2], m.p.x + m.p.y)
    m.flag = false
    m.name += "!"
    m.f += 0.25
    m.nums[1] = 20
    m.p.x += 10
    m.p.y = 80
    println("{} {} {} {}", m.flag, m.name == "first!", m.f == 1.75, m.nums[1])
    println("{} {}", m.p.x, m.p.y)
    let m2 = Mixed {
        flag: false,
        name: "first!",
        f: 1.75,
        nums: [1, 20, 3],
        p: Point { x: 17, y: 80 },
    }
    println("{} {}", m == m2, m.nums == m2.nums)
    var m3 = Mixed {
        flag: true,
        name: "x",
        f: 0.5,
        nums: [1],
        p: Point { x: 1, y: 2 },
    }
    m3.f = 2.0
    m3.p = Point { x: 30, y: 40 }
    m3.nums[0] = 7
    println("{} {} {}", m3.f == 2.0, m3.p.x + m3.p.y, m3.nums[0])

    var arr = [Point { x: 1, y: 2 }, Point { x: 3, y: 4 }]
    println("{} {} {}", arr.len(), arr[0].x, arr[1].y)
    arr[0].x = 100
    arr[1].y += 5
    println("{} {}", arr[0].x, arr[1].y)
    arr.push(Point { x: 6, y: 7 })
    println("{} {} {}", arr.len(), arr[2].x, arr[2].y)
    let arr_eq = [Point { x: 100, y: 2 }, Point { x: 3, y: 9 }, Point { x: 6, y: 7 }]
    println("{} {}", arr == arr_eq, arr == [Point { x: 1, y: 2 }])

    var matrix = [ [1, 2], [3, 4]]
    matrix[1][1] = 40
    println("{} {} {}", matrix[0][1], matrix[1][1], matrix == [ [1, 2], [3, 40]])

    let b: Box<Int> = Box { value: 42 }
    let nb: Box<Box<Int>> = Box { value: b }
    println("{} {}", b.value, nb.value.value)

    let s = Point { x: 2, y: 3 }
    let field = s.x
    println("{}", field)
}
