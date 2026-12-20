// Regression: subtracting a large literal (>= 4096, outside the 12-bit
// addi/subi range) used to compute ADDITION on the ARM64 register-promoted
// fast path, and the same double negation affected compound `-=`/`+=` with
// large literals.  All forms below must match ordinary arithmetic.
fn main() {
    println("{}", 100 - 4096)
    println("{}", 100 - 4095)
    println("{}", 100 - 4097)
    let x = 100000
    let c = 65536
    println("{}", x - c)
    println("{}", x - 65536)
    println("{}", x + 65536)
    println("{}", x - (-5000))
    println("{}", x + (-5000))
    println("{}", 0 - 262144)
    println("{}", 0 - 9223372036854775807)
    var y = 100000
    y -= 5000
    println("{}", y)
    y += 5000
    println("{}", y)
    y -= 65536
    println("{}", y)
    y += 65536
    println("{}", y)
    y -= -5000
    println("{}", y)
    y += -5000
    println("{}", y)
    let d = 10
    println("{}", d - 4096)
    println("{}", 10.0 - 4096.0)
    var s = 5000
    s -= 5000
    println("{}", s)
    s -= 4096
    println("{}", s)
}
