fn add(a: Int, b: Int) -> Int { a + b }
fn sum8(a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int) -> Int {
    a + b + c + d + e + f + g + h
}
fn fsum(a: Float, b: Float, c: Float) -> Float { a + b * c }
fn favg(a: Float, b: Float) -> Float { (a + b) / 2.0 }
fn freq(n: Int, acc: Float) -> Float {
    if n <= 0 { acc } else { freq(n - 1, acc + float(n) / 2.0) }
}
fn sign(n: Int) -> Int {
    if n > 0 { return 1 }
    if n < 0 { return -1 }
    return 0
}
fn noop() {}
fn main() {
    println("{}", add(2, 3))
    println("{}", sum8(1, 2, 3, 4, 5, 6, 7, 8))
    println("{}", fsum(1.5, 2.0, 3.0) == 7.5)
    println("{}", favg(3.0, 4.0) == 3.5)
    println("{}", freq(4, 0.0) == 5.0)
    println("{} {} {}", sign(-9), sign(0), sign(9))
    noop()
}
