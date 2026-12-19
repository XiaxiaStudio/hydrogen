fn main() {
    let m = Map { "a": 1 }
    println("before={}", m.len())
    println("{}", m["missing"])
    println("unreachable")
}
