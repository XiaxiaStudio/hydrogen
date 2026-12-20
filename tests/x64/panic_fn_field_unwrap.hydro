struct Holder {
    f: fn (Int) -> Int,
}

fn main() {
    let none: Option<Int> = Option::None
    let h = Holder { f: |x| none.unwrap() + x }
    println("{}", h.f(1))
}
