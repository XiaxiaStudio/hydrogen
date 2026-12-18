fn main() {
    let a = 17
    let b = 5
    println("{} {} {} {} {}", a + b, a - b, a * b, a / b, a % b)
    println("{} {} {} {}",-a,~a, a << 3, a >> 2)
    println("{} {} {}", a & b, a | b, a ^ b)
    var x = 10
    x += 5
    x -= 3
    x *= 4
    x /= 6
    x %= 5
    println("{}", x)
    x <<= 4
    x >>= 2
    x |= 1
    x &= 30
    x ^= 3
    println("{}", x)
    println("{} {} {}", abs(-12), min(3, 9), max(3, 9))
    let big = 9223372036854775807
    println("{}", big)
    let neg = -9223372036854775807
    println("{}", neg - 1)
}
