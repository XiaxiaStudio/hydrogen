// 探针：Map 访问/复制独立性/insert/remove/keys/values/clear/非字符串键
fn main() {
    var m = Map { "a": 1, "b": 2 }
    let copied = m
    var m2 = copied
    m2.insert("c", 3)
    m2.insert("a", 10)
    println("m={} {} m2={} {}", m.len(), m["a"], m2.len(), m2["a"])
    println("get={} contains={}", m.get("b").unwrap_or(-1), m.contains_key("c"))
    let removed = m2.remove("b")
    println("removed={} len={}", removed.unwrap_or(-1), m2.len())
    let ks = m2.keys()
    let vs = m2.values()
    println("keys={} {} {} values={} {} {}", ks.len(), ks.contains("a"), ks.contains("c"), vs.len(), vs.contains(10), vs.contains(3))
    let mm = Map { 1: "one", 2: "two" }
    println("intkey={}", mm[2])
    m2.clear()
    println("clear={}", m2.is_empty())
}
