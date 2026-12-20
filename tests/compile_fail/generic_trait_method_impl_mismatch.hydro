trait Mapper {
    fn map<U>(self, f: fn (U) -> U) -> U
}

struct X { v: Int }

impl Mapper for X {
    fn map<U, V>(self, f: fn (U) -> U) -> V { 0 }
}

fn main() {}
