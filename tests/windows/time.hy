// W1 time: now_ms() via GetSystemTimeAsFileTime (Unix epoch ms) and
// monotonic_ms() via QueryPerformanceCounter/Frequency; sleep_ms() via Sleep.
fn main() {
    let m0 = monotonic_ms()
    let n0 = now_ms()
    sleep_ms(30)
    let m1 = monotonic_ms()
    let n1 = now_ms()
    println("mono_pos={} mono_ok={}", m0 > 0 && m1 >= m0, m1 - m0 >= 25)
    println("now_pos={} now_ok={}", n0 > 1700000000000, n1 >= n0)
    sleep_ms(0)
    sleep_ms(-5)
    println("sleep_edge=ok")
}
