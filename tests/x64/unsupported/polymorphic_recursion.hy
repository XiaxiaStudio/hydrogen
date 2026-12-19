fn grow<T>(x: T) -> Int {
    grow( [x]) + 1
}

fn main() {
    println("{}", grow(1))
}
