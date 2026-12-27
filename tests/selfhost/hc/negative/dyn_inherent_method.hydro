trait Show {
    fn show(self) -> String
}

struct A { x: Int }

impl A {
    fn bump(self) -> Int { self.x + 1 }
}

impl Show for A {
    fn show(self) -> String { str(self.x) }
}

fn main() -> Int {
    let d: dyn Show = A { x: 1 }
    d.bump()
}
