struct Handler {
    f: fn (Int) -> Int,
}

fn main() {
    let s: Set<Handler> = Set {}
    println("{}", s.len())
}
