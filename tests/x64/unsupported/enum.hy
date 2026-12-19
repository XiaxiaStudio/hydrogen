enum Color { Red, Green }

fn main() {
    let c = Color::Red
    match c {
        Color::Red => println("red"),
        Color::Green => println("green"),
    }
}
