struct P { x: Int, y: Int }

fn f(p: P) -> Int {
    match p {
        P { x } => x,
    }
}

fn main() {}
