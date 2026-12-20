type Number = Int
const ANSWER: Int = 42
const GREETING = "hello"
const TWOPI: Float = PI * 2.0

fn classify(n: Int) -> String {
    if n < 0 { "neg" } else if n == 0 { "zero" } else { "pos" }
}

fn kind(n: Int) -> String {
    match n {
        0 => "zero",
        1 => "one",
        _ => "many",
    }
}

fn sum_range(a: Int, b: Int) -> Int {
    var s = 0
    for i in a..b {
        s += i
    }
    s
}

fn main() -> Int {
    println("{} {} {}", classify(-3), classify(0), classify(9))
    println("{} {} {}", kind(0), kind(1), kind(7))
    println("sum={} {}", sum_range(1, 5), sum_range(1, 1))
    var total = 0
    for i in 1..=6 {
        if i == 3 { continue }
        if i == 6 { break }
        total += i
    }
    println("total={}", total)
    var k = 0
    loop {
        k += 1
        if k >= 4 { break }
    }
    println("k={}", k)
    let y = if total > 5 { 10 } else { 20 }
    println("y={}", y)
    var arr = [5, 1, 4, 2, 3]
    arr[0] = 9
    arr[0] += 1
    arr.push(7)
    let removed = arr.remove(1)
    arr.insert(0, 0)
    arr.reverse()
    arr.sort()
    println("arr={} removed={} contains={} first={} last={} slice={}",
        arr, removed, arr.contains(4), arr.first(), arr.last(), arr.slice(1, 4))
    var words = ["a", "b", "c"]
    words.push("d")
    println("join={}", words.join("-"))
    let s = "  Hello, Hydrogen!  "
    println("trim='{}' len={} upper={} lower={} contains={} starts={} ends={}",
        s.trim(), s.trim().len(), s.trim().to_upper(), s.trim().to_lower(),
        s.contains("Hydro"), s.trim().starts_with("Hello"), s.trim().ends_with("!"))
    println("split={} replace={} repeat={} slice={}",
        "a,b,c".split(","), "banana".replace("na", "NA"), "ab".repeat(3), "abcdef".slice(1, 4))
    println("index={} parse={} {}", "xyz" [1], "123".parse_int(), "1.5".parse_float())
    println("chars={}", "abc".chars())
    var m = Map { "a": 1, "b": 2 }
    m.insert("c", 3)
    m["a"] = 10
    m["a"] += 5
    println("map a={} b={} len={} has={} get={}",
        m["a"], m["b"], m.len(), m.contains_key("c"), m.get("c"))
    let old = m.remove("b")
    println("removed={} has_b={} keys_len={} values_len={}",
        old, m.contains_key("b"), m.keys().len(), m.values().len())
    for c in "abc" {
        print("[{}]", c)
    }
    println()
    for x in [1, 2, 3] {
        print("{} ", x)
    }
    println()
    let f = (2.0).sqrt()
    println("sqrt={} abs={} int={} float={} math={} {} {}",
        f, (-5).abs(), (3.9).to_int(), 3.to_float(), (2.0).pow(3.0),
        sqrt(16.0), floor(3.7))
    println("{} {} {} {}", ANSWER, GREETING, TWOPI, "x={}" == "x={}")
    let inner = {
        let x = 5
        let y = x + 1
        y * 2
    }
    println("inner={}", inner)
    let n: Number = 7
    println("n={}", n)
    0
}
