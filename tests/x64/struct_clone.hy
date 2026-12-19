// H value semantics for structs and aggregates containing arrays/structs:
// binding, assignment, argument passing, return, struct field storage, array
// element storage, Array.push and filled_array all deep-copy aggregates.
struct Point { x: Int, y: Int }
struct Bag {
    items: Array<Point>,
    tags: Array<String>,
    name: String,
}
struct Holder { bag: Bag, p: Point }
struct S { xs: Array<Int> }
struct T { s: S }

fn make_bag(prefix: String) -> Bag {
    let p = Point { x: 1, y: 2 }
    Bag {
        items: [p, Point { x: 3, y: 4 }],
        tags: [prefix, prefix + "2"],
        name: prefix,
    }
}

fn bump(p: Point) -> Point {
    let q = p
    var r = q
    r.x += 100
    r
}

fn main() {
    var bag = make_bag("b")
    let copy = bag
    bag.items[0].x = 10
    bag.items.push(Point { x: 5, y: 6 })
    bag.tags[0] = "changed"
    bag.name += "!"
    println("{} {} {}", copy.items[0].x, copy.items.len(), copy.tags[0])
    println("{} {} {}", bag.items[0].x, bag.items.len(), bag.tags[0])
    println("{} {} {}", copy.name, bag.name, copy == bag)

    var h = Holder { bag: make_bag("h"), p: Point { x: 7, y: 8 } }
    var h2 = h
    h.bag.items[1].y = 40
    h.bag.tags.push("z")
    h.p.x = 70
    println("{} {} {}", h2.bag.items[1].y, h2.bag.tags.len(), h2.p.x)
    println("{} {} {}", h.bag.items[1].y, h.bag.tags.len(), h.p.x)
    h2.bag = h.bag
    h.bag.items[0].x = 99
    println("{} {} {}", h2.bag.items[0].x, h.bag.items[0].x, h2.bag == h.bag)

    let p = Point { x: 2, y: 3 }
    let p2 = bump(p)
    println("{} {} {} {}", p.x, p.y, p2.x, p2.y)
    var arr = [p, p2]
    var elem = arr[0]
    elem.x = 55
    arr[1] = elem
    arr[0].y = 66
    println("{} {} {}", arr[0].x, arr[0].y, p.x)
    println("{} {} {}", arr[1].x, arr[1].y, p2.x)

    var filled = filled_array(Point { x: 5, y: 6 }, 3)
    filled[1].x = 50
    println("{} {} {}", filled[0].x, filled[1].x, filled[2].x)

    var rows = filled_array( [1, 2], 2)
    rows[0][0] = 9
    println("{} {} {}", rows[0][0], rows[1][0], rows[0] == [9, 2])
    var rows2 = [ [1, 2], [3, 4]]
    var rows3 = rows2
    rows3[0][0] = 77
    println("{} {} {}", rows2[0][0], rows3[0][0], rows2 == rows3)

    var empty: Array<Point> = []
    var word = "seed"
    let one = Point { x: word.len(), y: 1 }
    empty.push(one)
    word += "!"
    println("{} {}", empty[0].x, word)

    var nested = [ [1], [2]]
    nested[1].push(3)
    nested[0].push(9)
    println("{} {} {} {}", nested[0].len(), nested[1].len(), nested[0][1], nested[1][1])
    var t = T { s: S { xs: [] } }
    t.s.xs.push(5)
    t.s.xs.push(6)
    println("{} {} {}", t.s.xs.len(), t.s.xs[0], t.s.xs[1])
    var rows_push = filled_array( [1, 2], 2)
    rows_push[0].push(3)
    println("{} {} {}", rows_push[0].len(), rows_push[1].len(), rows_push[0] == [1, 2, 3])
}
