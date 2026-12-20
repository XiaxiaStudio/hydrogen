fn main() -> Int {
    // Literal storage order and indexing.
    var m = Map { "a": 1, "b": 2 }
    println("m={} len={} a={} b={}", m, m.len(), m["a"], m["b"])
    // Duplicate literal keys keep the first stored position/key and replace
    // the value.
    var d = Map { "a": 1, "b": 2, "a": 3 }
    println("dup={} len={} a={}", d, d.len(), d["a"])
    // Index assignment and compound assignment.
    m["c"] = 3
    m["a"] += 10
    println("assign={}", m)
    // Methods: insert (set semantics keeps the stored key position), len,
    // is_empty, get, contains_key, remove.
    m.insert("d", 4)
    m.insert("b", 20)
    println("insert={} len={} empty={}", m, m.len(), m.is_empty())
    println("get={} {} contains={} {}", m.get("c"), m.get("z"), m.contains_key("d"),
        m.contains_key("z"))
    let r = m.remove("b")
    println("removed={} len={} m={}", r, m.len(), m)
    let missing = m.remove("nope")
    println("missing_remove={} len={}", missing, m.len())
    let ks = m.keys()
    let vs = m.values()
    println("keys={} values={}", ks, vs)
    m.clear()
    println("cleared={} len={} empty={}", m, m.len(), m.is_empty())
    m.insert("again", 9)
    println("reuse={}", m)
    // Empty map.
    let empty: Map<String, Int> = Map {}
    println("empty={} len={} is_empty={} eq={} keys={} values={}", empty, len(empty),
        empty.is_empty(), empty == Map {}, empty.keys(), empty.values())
    // Bool, Int and Float keys.
    var bm: Map<Bool, String> = Map { true: "yes", false: "no" }
    println("bool={} {} {} keys={}", bm, bm[true], bm.get(false), bm.keys())
    var im = Map { 1: "one", 2: "two" }
    im[2] += "!"
    println("int={} get={} vals={}", im, im.get(1), im.values())
    var fm = Map { 1.5: "x",-0.0: "z" }
    println("float={} {} {}", fm, fm[1.5], fm[0.0])
    // String values and compound concatenation.
    var sm = Map { "s": "hi" }
    sm["s"] += "!"
    sm["t"] = "new"
    println("str={}", sm)
    // remove() moves the last entry into the hole (storage order changes).
    var rmap = Map { "k1": 1, "k2": 2, "k3": 3, "k4": 4 }
    let rv = rmap.remove("k2")
    println("swap={} rv={}", rmap, rv)
    println("swap_keys={} swap_vals={}", rmap.keys(), rmap.values())
    // Growth across several capacity doublings, then removals.
    var g: Map<Int, Int> = Map {}
    var i = 0
    while i < 40 {
        g[i] = i * i
        i += 1
    }
    var sum = 0
    i = 0
    while i < 40 {
        if g.contains_key(i) {
            sum += g[i]
        }
        i += 1
    }
    println("growth len={} sum={} has={} {}", g.len(), sum, g.contains_key(39),
        g.contains_key(40))
    i = 0
    while i < 40 {
        if i % 2 == 0 {
            let rem = g.remove(i)
            if rem.is_some() {
                sum -= rem.unwrap()
            }
        }
        i += 1
    }
    println("after_removes len={} sum={} keys0={}", g.len(), sum, g.keys())
    // Arrays stored in a map: push/insert/pop/sort/reverse through the map
    // index write the (possibly moved) array pointer back into the map.
    var ma: Map<String, Array<Int>> = Map { "a": [1, 2], "b": [3] }
    ma["a"].push(4)
    ma["a"].insert(0, 0)
    let popped = ma["a"].pop()
    ma["a"].sort()
    ma["b"].reverse()
    println("ma={} popped={}", ma, popped)
    let vals = ma.values()
    println("vals={} len={}", vals, vals.len())
    // Equality is order-independent.
    println("eq={} {} {}", Map { "a": 1, "b": 2 } == Map { "b": 2, "a": 1 },
        Map { "a": 1 } != Map { "a": 2 }, Map { 1: "x" } == Map { 1: "x" })
    0
}
