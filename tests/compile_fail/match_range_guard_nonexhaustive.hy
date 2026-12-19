fn f(x: Int) -> Int {
    match x {
            ..=9 if true => 1,
        10.. => 2,
    }
}

fn main() {}
