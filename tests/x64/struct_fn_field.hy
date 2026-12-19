struct Holder {
    f: fn (Int) -> Int,
}

fn main() {
    let h = Holder { f: |x| x + 1 }
    println("{}", h.f(2))
}
