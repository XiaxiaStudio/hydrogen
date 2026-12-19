fn main() {
    while let Option::Some(v) = Option::Some(1) {
        println("{}", v)
        break
    }
    println("{}", v)
}
