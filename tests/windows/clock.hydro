// W1 clock(): monotonic seconds since the first call (QueryPerformanceCounter
// nanoseconds minus the lazily captured first-call epoch), mirroring the
// Linux/ARM64 runtime semantics.
fn main() {
    let c0 = clock()
    sleep_ms(25)
    let c1 = clock()
    println("first_small={} monotonic={} elapsed_ok={}", c0 >= 0.0 && c0 < 2.0, c1 >= c0, c1 - c0 >= 0.01 && c1 - c0 < 30.0)
    let c2 = clock()
    println("again={}", c2 >= c1)
}
