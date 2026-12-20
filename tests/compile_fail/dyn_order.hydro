trait Show {
    fn show(self) -> String
}

struct A { x: Int }

impl Show for A {
    fn show(self) -> String { str(self.x) }
}

fn main() -> Int {
    let a: dyn Show = A { x: 1 }
    let b: dyn Show = A { x: 2 }
    if a < b {
        1
    } else {
        0
    }
}
