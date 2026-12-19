trait Show {
    fn show(self) -> String
}

struct A { x: Int }

fn main() -> Int {
    let x: Show = A { x: 1 }
    0
}
