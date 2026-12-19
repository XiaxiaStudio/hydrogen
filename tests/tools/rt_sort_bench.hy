// Dedicated Int.sort() microbenchmark: build the same 2,000,000-element LCG
// input as benchmarks/sort.hy, then time only arr.sort() with monotonic_ms().
// Output: sort_ms=<ms> checksum=<same checksum as benchmarks/sort.hy>
fn main() {
    let n = 2000000
    var arr: Array<Int> = []
    var x = 123456789
    for i in 0..n {
        x = (x * 48271) % 2147483647
        arr.push(x)
    }
    let t0 = monotonic_ms()
    arr.sort()
    let t1 = monotonic_ms()
    var checksum = 0
    for i in 0..n {
        checksum = (checksum + (i + 1) * arr[i]) % 1000000007
    }
    println("sort_ms={} checksum={}", t1 - t0, checksum)
}
