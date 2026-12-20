// 探针：clock() 首调用纪元与单调性、monotonic_ms/now_ms 基本断言（避免依赖绝对时间/不稳定断言）
fn main() {
    let c0 = clock()
    sleep_ms(25)
    let c1 = clock()
    println("first_small={} monotonic={} elapsed_ok={}", c0 >= 0.0 && c0 < 2.0, c1 >= c0, c1 - c0 >= 0.01 && c1 - c0 < 30.0)
    let m0 = monotonic_ms()
    sleep_ms(15)
    let m1 = monotonic_ms()
    println("mono_ok={} {}", m0 > 0 && m1 >= m0, m1 - m0 >= 10)
    let c2 = clock()
    println("now_pos={} clock_again={}", now_ms() > 1700000000000, c2 >= c1)
}
