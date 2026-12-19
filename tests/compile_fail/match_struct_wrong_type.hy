struct A { x: Int }
struct B { x: Int }

fn f(a: A) -> Int {
    match a {
        B { x } => x,
    }
}

fn main() {}
