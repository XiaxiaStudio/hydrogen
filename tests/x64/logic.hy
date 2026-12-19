fn side(v: Int) -> Bool {
    print("s{} ", v)
    v != 0
}

fn main() {
    println("{}", false && side(1))
    println("{}", true || side(2))
    println("{}", true && side(3))
    println("{}", false || side(4))
    println("{}",!(false && side(5)))
    let a = 1 + 1 == 3
    let b = 2 * 2 == 4
    println("{} {} {}", a, b, a && b)
    println("{}", (1 + 1 == 2) && (2 + 2 == 4))
    println("{}", (1 + 1 == 3) || (2 + 2 == 4))
    let y = if (1 + 1 == 3) && (1 / 0 == 0) { 1 } else { 2 }
    let z = if (1 + 1 == 2) || (1 / 0 == 0) { 3 } else { 4 }
    println("{}", y)
    println("{}", z)
    var calls = 0
    let w = {
        let t = {
            calls += 1
            true
        }
        t && {
            calls += 1
            false
        }
    }
    println("{} {}", w, calls)
}
