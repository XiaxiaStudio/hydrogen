const A: Int = B * 3 + later()
const B: Int = 2
const ORIGIN: Point = Point { x: 1, y: 2 }
const NUMS = [1, 2, 3]
const TABLE = Map { "a": 1, "b": 2 }

struct Point { x: Int, y: Int }
struct Empty {}

enum Color { Red, Green, Blue }

impl Color {
    fn first() -> Color { Color::Red }
    fn is_red(self) -> Bool {
        match self {
            Color::Red => true,
            _ => false,
        }
    }
}

fn later() -> Int { 4 }

fn fail() -> Never { panic("fail") }

fn diverge(x: Int) -> Int {
    if x == 0 { fail() } else { x }
}

fn match_never(o: Option<Int>) -> Int {
    match o {
        Option::Some(x) => x,
        Option::None => fail(),
    }
}

fn loop_return() -> Int {
    loop {
        return 42
    }
}

fn main() -> Int {
    println("A={} B={} later={}", A, B, later())
    println("origin={} x={} nums={} table_a={}", ORIGIN, ORIGIN.x, NUMS, TABLE["a"])
    let e = Empty {}
    println("empty={} eq={} color={} is_red={} first={}",
        e, e == Empty {}, Color::Blue, Color::Red.is_red(), Color::first())
    println("diverge={} {} {}", diverge(5), match_never(Option::Some(7)), loop_return())
    println("{}", match_never(Option::Some(3)))
    println("short={} {}", false && (panic("no") == 1), true || (panic("no") == 1))
    println("bits={} {} {} {} {}", 6 & 3, 6 | 3, 6 ^ 3, 1 << 4, 16 >> 2)
    println("minmax={} {} {}", min(3, 5), max(3.5, 2.0), str(ORIGIN))
    let printed = print("x")
    println("{}", printed)
    println("{{}} {}", "ok")
    let s = "hello"
    println("cmp={} {} {}", s == "hello", s < "world", s != "x")
    0
}
