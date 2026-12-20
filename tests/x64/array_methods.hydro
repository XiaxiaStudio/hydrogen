fn main() -> Int {
    var a = [3, 1, 4, 1, 5, 9, 2]
    println("{} {} {}", a.len(), a.contains(4), a.contains(7))
    println("{} {} {} {}", a.first(), a.last(), a.pop(), a)
    println("{} {} {}", a.first(), a.last(), a)
    var b = [1, 2, 3, 4, 5]
    println("{} {} {}", b.slice(1, 3), b.slice(-5, 3), b.slice(2, 100))
    println("{} {} {}", b.slice(3, 1), b.slice(10, 20), b.slice(-3,-1))
    b.insert(0, 0)
    b.insert(b.len(), 6)
    println("{}", b)
    let r1 = b.remove(0)
    let r2 = b.remove(b.len() - 1)
    println("{} {} {}", r1, r2, b)
    var c = [5, 2, 8, 1, 9, 3]
    c.sort()
    println("{} {}", c, c.contains(8))
    c.reverse()
    println("{}", c)
    c.clear()
    println("{} {} {} {}", c.len(), c.is_empty(), c.first(), c.last())
    println("{}", c.pop())
    println("{}", c.contains(1))
    var empty: Array<Int> = []
    println("{} {} {} {}", empty.first(), empty.last(), empty.pop(), empty.slice(0, 5))
    var fs = [2.5,-1.0, 3.5, 0.0]
    fs.sort()
    println("{} {} {}", fs, fs.contains(-1.0), fs.slice(1, 3))
    var ss = ["pear", "apple", "fig"]
    ss.sort()
    println("{} {} {}", ss, ss.contains("fig"), ss.join("|"))
    println("{} {} {}", ss.join(""), ss.slice(0, 2).join(","), ["a"].join("--"))
    var bs = [true, false, true]
    bs.reverse()
    println("{} {} {}", bs, bs.contains(false), bs.slice(1, 3))
    bs.insert(1, false)
    bs.remove(0)
    bs.push(true)
    println("{}", bs)
    0
}
