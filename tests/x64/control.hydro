fn classify(n: Int) -> String {
    if n < 0 { "neg" }
    else if n == 0 { "zero" }
    else { "pos" }
}

fn find(n: Int) -> Int {
    for i in 0..100 {
        if i == n { return i * 10 }
    }
        -1
}

fn main() {
    println("{} {} {}", classify(-5), classify(0), classify(7))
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
    for z in 5..5 {
        print("{} ", z)
    }
    for z in 5..=5 {
        print("{} ", z)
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
    let y = if 1 > 2 { 1 } else if 2 > 3 { 2 } else { 3 }
    let z = { let t = 4; t * t }
    var w = 0
    let w2 = { let w = 5; w + 1 }
    w += w2
    println("{} {} {} {} {}", x, y, z, w, w2)
    println("{} {}", find(5), find(200))
    var sum = 0
    for a in 0..4 {
        for b in 0..4 {
            if b == 2 { continue }
            if a == 3 { break }
            sum += a * 10 + b
        }
        if a == 2 { break }
    }
    println("{}", sum)
    var k = 0
    loop {
        k += 1
        if k < 3 { continue }
        break
    }
    println("{}", k)
    var flag = 0
    if 1 < 2 { flag = 7 }
    println("{}", flag)
    for top in 9223372036854775806..=9223372036854775807 {
        println("edge={}", top)
    }
}
