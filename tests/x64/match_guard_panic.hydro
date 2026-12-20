fn checked(n: Int) -> Bool {
    if n < 0 { panic("guard boom") }
    n > 100
}

fn main() {
    // The pattern (0) does not match 5, so this guard must not run.
    let a = match 5 {
        0 if checked(-1) => "zero",
        n if checked(n) => "big",
        _ => "small",
    }
    println("a={}", a)
    println("before panic")
    let b = match -1 {
        n if checked(n) => "big",
        _ => "small",
    }
    println("b={}", b)
}
