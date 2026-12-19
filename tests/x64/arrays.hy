fn make() -> Array<Int> {
    var a = [1, 2]
    a
}

fn id(a: Array<Int>) -> Array<Int> { a }

fn main() {
    var a = [3, 1, 4, 1, 5]
    println("{} {} {}", a.len(), len(a), a[0] + a[4])
    a[2] = 10
    a[0] += 7
    println("{} {} {}", a[0], a[2], a[4])
    var b: Array<Int> = []
    for i in 0..5 { b.push(i * i) }
    println("{} {} {} {}", b.len(), b[0], b[4], b.is_empty())
    var c = filled_array(7, 4)
    c[2] = 9
    println("{} {} {}", c.len(), c[2], c[3])
    var flags = filled_array(false, 5)
    flags[1] = true
    flags[3] = true
    println("{} {} {}", flags[0], flags[1], flags[3])
    var names = ["b", "a", "c"]
    names.push("d")
    println("{} {} {}", names[0], names[1], names[3])
    var fs = [1.5, 2.5]
    fs.push(3.5)
    fs[0] = 9.5
    fs[1] += 0.5
    println("{} {} {}", fs[0] == 9.5, fs[1] == 3.0, fs[2] == 3.5)
    var empty: Array<Int> = []
    println("{} {}", empty.len(), empty.is_empty())
    var big: Array<Int> = []
    for i in 0..100 { big.push(i) }
    var s = 0
    for i in 0..100 { s += big[i] }
    println("{} {} {} {}", big.len(), big[0], big[99], s)
    var x = [1, 2, 3]
    var y = x
    y.push(4)
    println("{} {}", x.len(), y.len())
    x[0] = 99
    println("{} {}", x[0], y[0])
    var z = make()
    z.push(5)
    println("{} {}", z.len(), make().len())
    var w = id(y)
    w.push(7)
    println("{} {}", y.len(), w.len())
    println("{}", filled_array(7, 0).len())
}
