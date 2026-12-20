// 探针：整数边界（回绕、INT64_MIN 的 abs/neg/div/mod、str/int 往返、移位、min/max）
fn main() {
    println("{}", 0xFFFFFFFFFFFFFFFF)
    println("{}", 0x8000000000000000)
    println("{}", 0x7FFFFFFFFFFFFFFF)
    let m = -9223372036854775807 - 1
    println("m={} abs={} neg={}", m, abs(m),-m)
    println("div={} mod={} mul={}", m / -1, m % -1, m * -1)
    println("strm={}", str(m))
    println("rt={}", int(str(m)) == m)
    println("wrap={}", 9223372036854775807 + 1 == m)
    println("{} {} {}", 1 << 63,-8 >> 1, 6 & 3)
    println("{} {} {}", min(3, 5), max(-2,-7), 6 | 3)
}
