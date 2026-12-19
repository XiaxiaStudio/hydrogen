trait Greeter {
    fn name(self) -> String
    fn greet(self) -> String { "Hi " + self.name() }
}

struct P { x: Int }

impl Greeter for P {
    fn name(self) -> String { "P" }
    fn greet(self) -> Int { 7 }
}

fn main() {}
