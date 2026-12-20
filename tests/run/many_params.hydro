struct Pair { a: Int, b: Int }
enum Tag { Zero, One(Int), Two(Int, Int) }

fn sum9(a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int, i: Int) -> Int {
    a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9
}

fn sum12(a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int, i: Int, j: Int, k: Int,
    l: Int) -> Int {
    a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9 + j * 10 + k * 11 + l * 12
}

fn recur11(n: Int, acc: Int, a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int,
    i: Int) -> Int {
    if n <= 0 {
        acc + a + i
    } else {
        recur11(n - 1, acc + n, a, b, c, d, e, f, g, h, i)
    }
}

fn join9(a: String, b: String, c: String, d: String, e: String, f: String, g: String, h: String,
    i: String) -> String {
    a + b + c + d + e + f + g + h + i
}

fn count_true(a: Bool, b: Bool, c: Bool, d: Bool, e: Bool, f: Bool, g: Bool, h: Bool, i: Bool,
    j: Bool) -> Int {
    (if a { 1 } else { 0 }) + (if b { 1 } else { 0 }) + (if c { 1 } else { 0 }) +
        (if d { 1 } else { 0 }) + (if e { 1 } else { 0 }) + (if f { 1 } else { 0 }) +
        (if g { 1 } else { 0 }) + (if h { 1 } else { 0 }) + (if i { 1 } else { 0 }) +
        (if j { 1 } else { 0 })
}

fn describe(prefix: String, a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int,
    flag: Bool, p: Pair, t: Tag, arr: Array<Int>, m: Map<String, Int>) -> String {
    let total = a + b + c + d + e + f + g + h
    let tag = match t {
        Tag::Zero => 0,
        Tag::One(x) => x,
        Tag::Two(x, y) => x * 10 + y,
    }
    let flagv = if flag { 1 } else { 0 }
    prefix + "|" + str(total) + "|" + str(flagv) + "|" + str(p.a + p.b) + "|" + str(tag) + "|" +
        str(arr[0] + arr[1]) + "|" + str(m["k"])
}

fn keep_arr(a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int, i: Int,
    arr: Array<Int>) -> Array<Int> {
    arr
}

fn main() -> Int {
    println("sum9={}", sum9(1, 2, 3, 4, 5, 6, 7, 8, 9))
    println("sum12={}", sum12(1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12))
    println("recur={}", recur11(4, 0, 1, 2, 3, 4, 5, 6, 7, 8, 9))
    println("nested={}", sum9(sum9(1, 2, 3, 4, 5, 6, 7, 8, 9), 2, 3, 4, 5, 6, 7, 8, 9))
    println("join9={}", join9("a", "b", "c", "d", "e", "f", "g", "h", "i"))
    println("bools={}", count_true(true, false, true, true, false, false, true, false, true, true))
    let pair = Pair { a: 20, b: 22 }
    let arr = [3, 4]
    let m = Map { "k": 5 }
    println("describe={}", describe("d", 1, 2, 3, 4, 5, 6, 7, 8, true, pair, Tag::Two(2, 3), arr, m))
    println("describe2={}", describe("e", 8, 7, 6, 5, 4, 3, 2, 1, false, Pair { a: 1, b: 2 },
        Tag::One(9), [10, 20], Map { "k": 30 }))
    var a2 = [1, 2]
    let b2 = keep_arr(1, 2, 3, 4, 5, 6, 7, 8, 9, a2)
    a2.push(3)
    println("clone={} {}", b2, a2)
    let mark = |s: String, v: Int| {
        println("arg:{}", s)
        v
    }
    println("order={}", sum9(mark("a", 1), mark("b", 2), mark("c", 3), mark("d", 4), mark("e", 5),
        mark("f", 6), mark("g", 7), mark("h", 8), mark("i", 9)))
    0
}
