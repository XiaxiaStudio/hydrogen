trait Merge {
    fn merge(self, other: Self) -> String
}

struct A { x: Int }

impl Merge for A {
    fn merge(self, other: Self) -> String { str(self.x + other.x) }
}

fn main() -> Int {
    let m: dyn Merge = A { x: 1 }
    0
}
