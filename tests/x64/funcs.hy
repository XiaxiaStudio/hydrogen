fn add(a: Int, b: Int) -> Int { a + b }

fn sum8(a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int) -> Int {
    a + b + c + d + e + f + g + h
}

fn sum9(a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int, i: Int) -> Int {
    a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6 + g * 7 + h * 8 + i * 9
}

fn fsum(a: Float, b: Float, c: Float) -> Float { a + b * c }

fn fsum10(a: Float, b: Float, c: Float, d: Float, e: Float, f: Float, g: Float, h: Float,
    i: Float, j: Float) -> Float {
    a + b + c + d + e + f + g + h + i + j
}

fn favg(a: Float, b: Float) -> Float { (a + b) / 2.0 }

fn mix(a1: Int, a2: Int, a3: Int, a4: Int, a5: Int, a6: Int, a7: Int, a8: Int,
    f1: Float, f2: Float, f3: Float, f4: Float, f5: Float, f6: Float, f7: Float, f8: Float,
    f9: Float, f10: Float) -> Float {
    let sumi = a1 + a2 * 2 + a3 * 3 + a4 * 4 + a5 * 5 + a6 * 6 + a7 * 7 + a8 * 8
    let sumf = f1 + f2 + f3 + f4 + f5 + f6 + f7 + f8 + f9 + f10
    float(sumi) + sumf
}

fn fib(n: Int) -> Int {
    if n < 2 { n } else { fib(n - 1) + fib(n - 2) }
}

fn freq(n: Int, acc: Float) -> Float {
    if n <= 0 { acc } else { freq(n - 1, acc + float(n) / 2.0) }
}

fn sign(n: Int) -> Int {
    if n > 0 { return 1 }
    if n < 0 { return -1 }
    return 0
}

fn noop() {}

fn cat3(a: String, b: Bool, c: String) -> String {
    format("{}:{}:{}", a, b, c)
}

fn many_mixed(a: Int, b: Float, c: String, d: Bool, e: Int, f: String, g: Int, h: Bool,
    s: String, arr: Array<Int>) -> String {
    let flag = if d && h { "T" } else { "F" }
    format("{} {} {} {} {} {} {} {} {} {}", a, b == 1.5, c, flag, e, f, g, h, s, arr[1])
}

fn main() {
    println("{}", add(2, 3))
    println("{}", sum8(1, 2, 3, 4, 5, 6, 7, 8))
    println("{}", sum9(1, 2, 3, 4, 5, 6, 7, 8, 9))
    println("{}", fsum(1.5, 2.0, 3.0) == 7.5)
    println("{}", fsum10(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.5) == 55.5)
    println("{}", favg(3.0, 4.0) == 3.5)
    println("{}", mix(1, 2, 3, 4, 5, 6, 7, 8, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0) == 259.0)
    println("{}", fib(15))
    println("{}", freq(4, 0.0) == 5.0)
    println("{} {} {}", sign(-9), sign(0), sign(9))
    noop()
    println("{}", cat3("k", false, "v"))
    println("{}", many_mixed(1, 1.5, "c", true, 5, "f", 7, true, "s", [10, 20, 30]))
}
