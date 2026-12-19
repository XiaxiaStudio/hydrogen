trait Converter {
    fn convert<T>(self, x: T) -> String
}

struct A { x: Int }

impl Converter for A {
    fn convert(self, x: Int) -> String { str(self.x + x) }
}

fn main() -> Int {
    let c: dyn Converter = A { x: 1 }
    0
}
