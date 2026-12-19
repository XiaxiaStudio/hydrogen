fn main() {
    let a = 17
    let b = 5
    println("{} {} {} {} {}", a + b, a - b, a * b, a / b, a % b)
    println("{} {} {} {} {}",-a,~a, a << 3, a >> 2, a & b)
    println("{} {} {}", a | b, a ^ b, a / -b)
    println("{} {}",-a / b,-a % b)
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
    println("{} {}",!(x == x),!(x != x))
    let big = 9223372036854775807
    println("{}", big)
    let minv = -9223372036854775807 - 1
    println("{} {} {}", minv, minv / -1, minv % -1)
    println("{} {} {}", 1 << 63, minv >> 63, 63 >> 1)
    println("{} {}", a == 17, a != 17)
    println("{} {} {} {} {}", a < b, a <= 17, a > b, a >= 17, b > a)
    println("{} {}", true && false, true || false)
}
