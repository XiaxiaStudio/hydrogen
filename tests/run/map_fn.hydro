fn main() -> Int {
    var m: Map<String, fn (Int) -> Int> = Map {}
    m.insert("inc", |x| x + 1)
    m["double"] = |x| x * 2
    m["triple"] = |x| x * 3
    println("{} {} {}", m["inc"](5), m["double"](5), m.get("triple").unwrap()(5))
    let arr = filled_array(|x: Int| x + 100, 2)
    println("{}", arr[0](1))
    0
}
