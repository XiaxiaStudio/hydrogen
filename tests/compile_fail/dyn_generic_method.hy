trait Converter {
    fn convert<U>(self, x: U) -> String
}

struct A { x: Int }

impl Converter for A {
    fn convert<U>(self, x: U) -> String { str(self.x) }
}

fn main() -> Int {
    let c: dyn Converter = A { x: 1 }
    0
}
