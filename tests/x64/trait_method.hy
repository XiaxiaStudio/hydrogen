trait Greet {
    fn hello(self) -> String
}

struct Person { name: String }

impl Greet for Person {
    fn hello(self) -> String { "hi " + self.name }
}

fn main() {
    let p = Person { name: "a" }
    println("{}", p.hello())
}
