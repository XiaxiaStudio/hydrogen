struct P { x: Int, y: Int }

fn f(p: P) -> Int {
    match p {
        P { x: a, y: _ } |P { x: _, y: 0 } => 1,
    }
}

fn main() {}
