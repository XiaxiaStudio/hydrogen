struct P {
    x: Int,
}

fn main() {
    var m: Map<String, P> = Map { "a": P { x: 1 } }
    println("start={}", m)
    m["missing"].x = 5
    println("unreachable")
}
