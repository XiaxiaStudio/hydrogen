struct P { x: Int }

fn f(p: P) -> Int {
    match p {
        P { x } |P {.. } => 1,
    }
}

fn main() {}
