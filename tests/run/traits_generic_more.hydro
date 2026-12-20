trait Show { fn show(self) -> String }

struct Box<T> { value: T }
struct Pair<A, B> { a: A, b: B }

impl Show for Int {
    fn show(self) -> String { "I" + str(self) }
}

impl Show for String {
    fn show(self) -> String { "S" + self }
}

impl <T: Show> Box<T> {
    fn show_static(x: T) -> String { x.show() }
    fn show_self(self) -> String { self.value.show() }
}

impl <A: Show, B: Show> Show for Pair<A, B> {
    fn show(self) -> String {
        self.a.show() + ":" + self.b.show()
    }
}

fn show_twice<T: Show>(v: T) -> String { v.show() + "/" + v.show() }

fn main() -> Int {
    println("{}", Box::show_static(5))
    println("{}", Box { value: 6 }.show_self())
    let p = Pair { a: 1, b: 2 }
    println("{}", p.show())
    println("{}", show_twice(p))
    println("{}", show_twice(Pair { a: "x", b: "y" }))
    0
}
