fn main() {
    var m = Map { "a": 1 }
    println("start={}", m)
    m["missing"] += 5
    println("unreachable={}", m)
}
