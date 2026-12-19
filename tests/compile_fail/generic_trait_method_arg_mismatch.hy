trait Mapper {
    fn map<U>(self, f: fn (U) -> U) -> U
}

struct X { v: Int }

impl Mapper for X {
    fn map<U>(self, f: fn (U) -> U) -> U { f(self.v) }
}

fn main() {
    let x = X { v: 1 }
    let y = x.map(5)
}
