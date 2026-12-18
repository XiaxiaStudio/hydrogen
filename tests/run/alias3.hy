type E = Option<Int>
    type C = Color
type BoxInt = Box<Int>

    struct Box<T> { value: T }
enum Color { Red, Green, Blue }

fn show_e(o: E) -> String {
    match o {
        E::Some(x) => "some " + str(x),
        E::None => "none",
    }
}

fn main() -> Int {
    let a = E::Some(5)
    let b: E = E::None
    let c = C::Red
    let b1 = BoxInt { value: 9 }
    println("{} {} {} {} {}", show_e(a), show_e(b), c, b1.value, E::Some(7).unwrap_or(0))
    match C::Green {
        C::Red => println("red"),
        C::Green => println("green"),
        C::Blue => println("blue"),
    }
    println("{}", match a { E::Some(v) => v * 2, E::None => -1 })
    0
}
