trait Show { fn show(self) -> String }

trait Mapper {
    fn map<U: Show>(self, f: fn (U) -> U) -> String
}

struct X { v: Int }
struct Bad { n: Int }

fn id_bad(b: Bad) -> Bad { b }

impl Mapper for X {
    fn map<U: Show>(self, f: fn (U) -> U) -> String { "mapped" }
}

fn main() {
    let x = X { v: 1 }
    let s = x.map(id_bad)
}
