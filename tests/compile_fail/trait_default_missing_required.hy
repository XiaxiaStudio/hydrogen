trait Greeter {
    fn name(self) -> String
    fn greet(self) -> String { "Hi " + self.name() }
}

struct P { x: Int }

impl Greeter for P {
    fn greet(self) -> String { "custom" }
}

fn main() {}
