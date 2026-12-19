struct P { x: Int }

enum E {
    A(P),
    B,
}

fn f(e: E) -> Int {
    match e {
        E::A(P { x: 0 }) => 1,
        E::B => 2,
    }
}

fn main() {}
