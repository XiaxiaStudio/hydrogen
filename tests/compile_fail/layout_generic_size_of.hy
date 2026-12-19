fn size_of_generic<T>(x: T) -> Int {
    size_of::<T>()
}

fn main() {
    println("{}", size_of_generic(1))
}
