fn main() {
    println("{}", 0xFFFFFFFFFFFFFFFF)
    println("{}", 0x8000000000000000)
    println("{}", 0x7FFFFFFFFFFFFFFF)
    println("{}",-9223372036854775807 - 1)
    let x = 0x8000000000000000
    println("{} {}", x == -9223372036854775807 - 1, x < 0)
    match x {
            -9223372036854775807 => println("bad"),
        _ => println("ok"),
    }
}
