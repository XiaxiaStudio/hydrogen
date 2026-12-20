fn classify(n: Int) -> String {
    if n < 0 { "neg" }
    else if n == 0 { "zero" }
    else { "pos" }
}

fn main() {
    println("{}", classify(-5))
    println("{}", classify(0))
    println("{}", classify(7))

    var total = 0
    var i = 1
    while i <= 10 {
        total += i
        i += 1
    }
    println("while={}", total)

    for j in 0..5 {
        print("{} ", j)
    }
    println("")
    for k in 1..=3 {
        print("{} ", k)
    }
    println("")

    var evens = 0
    for n in 0..20 {
        if n % 2 != 0 { continue }
        if n > 12 { break }
        evens += n
    }
    println("evens={}", evens)

    var count = 0
    loop {
        count += 1
        if count == 4 { break }
    }
    println("loop={}", count)

    let x = if 3 > 2 { 10 } else { 20 }
    let y = { let t = 4; t * t }
    println("{} {}", x, y)
}
