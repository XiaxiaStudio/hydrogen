struct P { x: Int, y: Int }

fn f(p: P) -> Int {
    match p {
        P { x: 1, x: 2, y } => 1,
    }
}

fn main() {}
