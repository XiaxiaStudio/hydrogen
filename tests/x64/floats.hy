fn main() {
    let a = 1.5
    let b = 2.25
    println("{}", a + b == 3.75)
    println("{}", a - b == -0.75)
    println("{}", a * b == 3.375)
    println("{}", b / a == 1.5)
    println("{} {} {}", a<b, b> a, a == 1.5)
    println("{} {} {}", a <= 1.5, b >= 2.25, b > 2.25)
    println("{} {} {}", int(3.9), int(-3.9), int(0.0))
    println("{}", float(7) == 7.0)
    println("{}", float(-7) + 1.0 == -6.0)
    let nan = 0.0 / 0.0
    println("{} {} {} {} {} {}", nan == nan, nan != nan, nan < 1.0, nan <= 1.0, nan > 1.0, nan >= 1.0)
    println("{} {}", 1.0 / 0.0 > 1.0e300, 1.0 / 0.0 == 1.0 / 0.0)
    println("{} {}", abs(-3.5) == 3.5, abs(-5))
    println("{} {} {}", min(3, 9), max(3, 9), min(1.5, 2.5) == 1.5)
    println("{} {}", max(1.5, 2.5) == 2.5, sqrt(16.0) == 4.0)
    println("{} {}", floor(2.7) == 2.0, ceil(2.1) == 3.0)
    println("{}",-a == -1.5)
    println("{}",-(-a) == 1.5)
    let c = 5.0 / 2.0
    println("{}", c == 2.5)
    println("{}", 2.0 * 3.0 + 1.0 == 7.0)
}
