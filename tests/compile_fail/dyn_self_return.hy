trait Cloner {
    fn clone_me(self) -> Self
}

struct A { x: Int }

impl Cloner for A {
    fn clone_me(self) -> Self { self }
}

fn main() -> Int {
    let c: dyn Cloner = A { x: 1 }
    0
}
