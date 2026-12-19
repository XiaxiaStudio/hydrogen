trait Greeter {
    fn name(self) -> String
    fn greet(self) -> String { self.name }
}

struct P { name: String }

impl Greeter for P {
    fn name(self) -> String { self.name }
}

fn main() {}
