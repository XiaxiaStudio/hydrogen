fn main() {
    let a = 1.5
    let b = 2.25
    println("{}", a + b == 3.75)
    println("{}", a - b == -0.75)
    println("{}", a * b == 3.375)
    println("{}", b / a == 1.5)
    println("{}", b % a == 0.75)
    println("{}",-a == -1.5)
    println("{} {} {} {}", a<b, b> a, a == 1.5, a != b)
    println("{} {} {}", sqrt(16.0) == 4.0, floor(2.7) == 2.0, ceil(2.1) == 3.0)
    println("{} {}", round(2.5) == 3.0, abs(-3.5) == 3.5)
    println("{} {} {}", min(1.5, 2.5) == 1.5, max(1.5, 2.5) == 2.5, int(3.9))
    println("{} {}", float(7) == 7.0, 3.9.to_int())
    println("{}", int(PI * 1000.0))
    println("{}", 0.1 + 0.2 == 0.30000000000000004)
    let c = 5.0 / 2.0
    println("{}", c == 2.5)
    println("{}", 2.0 * 3.0 + 1.0 == 7.0)
}
