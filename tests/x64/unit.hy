fn noop() {}

fn takes_unit(u: Unit) -> Int { 5 }

fn main() {
    let u = noop()
    println("{}", u)
    println("{}", takes_unit(u))
    print()
    println()
    let x = if false { 1 } else { 2 }
    println("{}", x)
    var y = 0
    while y < 3 { y += 1 }
    println("{}", y)
}
