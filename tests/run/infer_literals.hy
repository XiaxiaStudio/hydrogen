fn main() {
    let a = [Option::Some(1), Option::None, Option::Some(2)]
    let m = Map { "a": Option::Some(1), "b": Option::None }
    let m2 = Map { 1: [1, 2], 2: [] }
    println("{} {}", a, m["b"])
    println("{} {}", m2[1], m2[2])
}
