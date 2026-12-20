fn mark(tag: String, v: Bool) -> Bool {
    println("mark:{}", tag)
    v
}

fn main() {
    if mark("a", false) && mark("b", true) {
        println("bad1")
    } else {
        println("ok1")
    }
    if mark("c", true) || mark("d", false) {
        println("ok2")
    } else {
        println("bad2")
    }
    if (1 + 1 == 3) && (1 / 0 == 0) {
        println("bad3")
    } else {
        println("ok3")
    }
    if (1 + 1 == 2) || (1 / 0 == 0) {
        println("ok4")
    } else {
        println("bad4")
    }
    var i = 0
    let a = [1, 2, 3]
    while i < 3 && a[i] > 0 {
        i += 1
    }
    println("i={}", i)
    var n = 0
    while n < 3 && (n + 1 > 0) {
        n += 1
    }
    println("n={}", n)
}
