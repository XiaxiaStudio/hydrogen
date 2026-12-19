// Enums: unit/payload/multiple payload variants, generic data enums,
// Option/Result constructors, equality, value semantics on construction, and
// exhaustive nested pattern matching.
struct Point { x: Int, y: Int }

enum Color { Red, Green, Blue }
enum Shape { Circle(Int), Rect(Int, Int), Dot }
enum Inner { Small(Int), Big(Int, Int), Nil }
enum Wrap { W(Inner), X(Option<Int>), Y }
enum Item {
    Empty,
    One(Point),
    Many(Array<Point>),
    Flag(Bool, Float),
}
enum Maybe<T> { Just(T), Nothing }

struct Boxed {
    color: Color,
    item: Item,
    opt: Option<Int>,
    res: Result<Int, String>,
}

fn area(s: Shape) -> Int {
    match s {
        Shape::Circle(r) => 3 * r * r,
        Shape::Rect(w, h) => w * h,
        Shape::Dot => 0,
    }
}

fn color_name(c: Color) -> String {
    match c {
        Color::Red => "red",
        Color::Green => "green",
        Color::Blue => "blue",
    }
}

fn wrap_val(w: Wrap) -> Int {
    match w {
        Wrap::W(Inner::Small(n)) => n,
        Wrap::W(Inner::Big(a, b)) => a + b,
        Wrap::W(Inner::Nil) => 0,
        Wrap::X(Option::Some(v)) => v,
        Wrap::X(Option::None) => -1,
        Wrap::Y => -2,
    }
}

fn item_score(it: Item) -> Int {
    match it {
        Item::Empty => 0,
        Item::One(p) => p.x + p.y,
        Item::Many(ps) => ps.len() * 100 + ps[0].y,
        Item::Flag(b, f) => if b { 1 } else { 0 },
    }
}

fn flag_ok(it: Item) -> Bool {
    match it {
        Item::Flag(b, f) => b && f == 1.25,
        Item::Empty => false,
        Item::One(p) => false,
        Item::Many(ps) => false,
    }
}

fn maybe_score(m: Maybe<Int>) -> Int {
    match m {
        Maybe::Just(v) => v,
        Maybe::Nothing => -1,
    }
}

fn main() {
    let c = Shape::Circle(3)
    let r = Shape::Rect(4, 5)
    let d = Shape::Dot
    let d2 = Shape::Dot()
    println("{} {} {} {}", area(c), area(r), area(d), area(d2))
    println("{} {} {}", color_name(Color::Red), color_name(Color::Green), color_name(Color::Blue))
    println("{} {}", c == Shape::Circle(3), c == r)
    println("{} {}", d == d2, Color::Red != Color::Blue)
    println("{} {}", Color::Green == Color::Green, Color::Green == Color::Blue)

    println("{} {} {}", wrap_val(Wrap::W(Inner::Small(7))), wrap_val(Wrap::W(Inner::Big(2, 3))), wrap_val(Wrap::W(Inner::Nil)))
    println("{} {} {}", wrap_val(Wrap::X(Option::Some(8))), wrap_val(Wrap::X(Option::None)), wrap_val(Wrap::Y))

    println("{} {} {} {}", item_score(Item::Empty), item_score(Item::One(Point { x: 2, y: 3 })), item_score(Item::Many( [Point { x: 1, y: 4 }])), item_score(Item::Flag(true, 1.25)))
    println("{} {}", flag_ok(Item::Flag(true, 1.25)), flag_ok(Item::Flag(false, 1.25)))

    println("{} {}", maybe_score(Maybe::Just(9)), maybe_score(Maybe::Nothing))
    let mj: Maybe<Int> = Maybe::Just(9)
    let mn: Maybe<Int> = Maybe::Nothing
    println("{} {} {}", mj == Maybe::Just(9), mn == Maybe::Nothing, mj == Maybe::Nothing)

    var o1 = Option::Some(4)
    let o2: Option<Int> = Option::None
    let o3 = Option::Some(6)
    println("{} {} {}", o1 == Option::Some(4), o1 == o2, o1 != o3)
    let e1: Result<Int, String> = Result::Ok(8)
    let e2: Result<Int, String> = Result::Err("bad")
    println("{} {} {}", e1 == Result::Ok(8), e2 == Result::Err("bad"), e1 == e2)
    let rf: Result<Float, String> = Result::Ok(1.5)
    println("{} {}", Option::Some("a") == Option::Some("a"), rf == Result::Ok(1.5))
    let nan = 0.0 / 0.0
    let nf1: Option<Float> = Option::Some(nan)
    let nf2: Option<Float> = Option::Some(nan)
    println("{} {}", nf1 == nf2, nf1 != nf2)

    // Enum payload construction clones aggregate values.
    var arr = [Point { x: 1, y: 2 }, Point { x: 3, y: 4 }]
    let many = Item::Many(arr)
    arr[0].x = 99
    arr.push(Point { x: 5, y: 6 })
    let expected_many = Item::Many( [Point { x: 1, y: 2 }, Point { x: 3, y: 4 }])
    println("{} {}", many == expected_many, item_score(many))

    // Arrays of enums: element storage copies values; match works on array
    // element scrutinees.
    var opts: Array<Option<Int>> = [Option::Some(3), Option::None]
    match opts[0] {
        Option::Some(v) => println("opt0 {}", v),
        Option::None => println("opt0 none"),
    }
    match opts[1] {
        Option::Some(v) => println("opt1 {}", v),
        Option::None => println("opt1 none"),
    }
    let opts2 = opts
    opts[0] = Option::None
    let opts3: Array<Option<Int>> = [Option::Some(3), Option::None]
    println("{} {} {}", opts2[0] == Option::Some(3), opts[0] == Option::None, opts2 == opts3)

    // Structs with enum fields, field reads/writes and value semantics.
    var b = Boxed {
        color: Color::Red,
        item: Item::One(Point { x: 7, y: 8 }),
        opt: Option::Some(5),
        res: Result::Ok(9),
    }
    println("{} {} {} {}", color_name(b.color), item_score(b.item), b.opt == Option::Some(5), b.res == Result::Ok(9))
    match b.opt {
        Option::Some(v) => println("field some {}", v),
        Option::None => println("field none"),
    }
    b.color = Color::Blue
    b.item = Item::Flag(true, 1.25)
    b.opt = Option::None
    b.res = Result::Err("oops")
    println("{} {} {} {}", color_name(b.color), flag_ok(b.item), b.opt == Option::None, b.res == Result::Err("oops"))
    let b2 = Boxed {
        color: Color::Blue,
        item: Item::Flag(true, 1.25),
        opt: Option::None,
        res: Result::Err("oops"),
    }
    println("{} {}", b == b2, color_name(Color::Green) == "green")
}
