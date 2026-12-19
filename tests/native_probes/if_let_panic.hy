// Probe: panic inside an `if let` / `while let` body propagates (exit 101).
fn main() {
    var o: Option<Int> = Option::Some(1)
    if let Option::Some(v) = o {
        println("if-let body {}", v)
        o = Option::Some(2)
    }
    while let Option::Some(v) = o {
        println("while-let body {}", v)
        panic("if-let boom")
    }
    println("unreachable")
}
