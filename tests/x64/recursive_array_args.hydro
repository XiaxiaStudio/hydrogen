// Regression: aggregate call arguments are shared, not cloned at every call.
// This recursion passes a 30,000-element array 30,000 times; the old
// clone-at-call-boundary behaviour allocated roughly 7 GB and was OOM-killed.
fn walk(a: Array<Int>, n: Int, acc: Int) -> Int {
    if n <= 0 { return acc }
    walk(a, n - 1, acc + a[n % a.len()])
}

fn make(n: Int) -> Array<Int> {
    var out: Array<Int> = []
    for i in 0..n {
        out.push(i * 3 + 1)
    }
    out
}

fn main() {
    let a = make(30000)
    println("{}", walk(a, 30000, 0))
    println("{}", walk(a, 5, 0))
    let b = a
    println("{}", b.len())
}
