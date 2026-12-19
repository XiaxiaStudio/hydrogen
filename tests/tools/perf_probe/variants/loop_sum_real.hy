// Real-loop loop_sum probe: n comes from argv (default 50000000) so future
// constant propagation/closed-form passes cannot fold the loop away.
// Compare with loop_sum_real.cpp (g++ -O3 with volatile n).
fn sum_to(n: Int) -> Int {
    var s = 0
    var i = 1
    while i <= n {
        s += i
        i += 1
    }
    s
}

fn main() {
    let a = args()
    var n = 50000000
    if a.len() > 1 {
        n = a[1].parse_int().unwrap_or(50000000)
    }
    println("{}", sum_to(n))
}
