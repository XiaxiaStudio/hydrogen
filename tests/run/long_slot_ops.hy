// Large-frame locals: non-promoted slots beyond the 256-byte LDUR range.
// Regression: loading a second operand used X16 as an address scratch and
// clobbered the first operand held in X16 (arithmetic/comparison garbage).
fn main() {
    var p0 = 0
    var p1 = 1
    var p2 = 2
    var p3 = 3
    var p4 = 4
    var p5 = 5
    var p6 = 6
    var p7 = 7
    var p8 = 8
    var p9 = 9
    var q0 = 0
    var q1 = 3
    var q2 = 6
    var q3 = 9
    var q4 = 12
    var q5 = 15
    var q6 = 18
    var q7 = 21
    var q8 = 24
    var q9 = 27
    var q10 = 30
    var q11 = 33
    var q12 = 36
    var q13 = 39
    var q14 = 42
    var q15 = 45
    var q16 = 48
    var q17 = 51
    var q18 = 54
    var q19 = 57
    var a = 7
    var b = 3
    let add = a + b
    let sub = a - b
    let mul = a * b
    let div = a / b
    let mod = a % b
    let band = a & b
    let bor = a | b
    let bxor = a ^ b
    println("arith={} {} {} {} {} {} {} {}", add, sub, mul, div, mod, band, bor, bxor)
    println("cmp={} {} {} {} {} {}", a < b, a <= b, a == b, a != b, a > b, a >= b)
    var checks = 0
    if a + b == 10 { checks += 1 }
    if a - b < 5 { checks += 1 }
    if (a * b == 21) && (a / b == 2) { checks += 1 }
    if (a < b) || (a == 7) { checks += 1 }
    var i = 0
    while i < a && i * b < 16 { i += 1 }
    println("checks={} i={} tail={}", checks, i, add + sub + mul + div + mod + band + bor + bxor + p0 + p9 + q0 + q19)
}
