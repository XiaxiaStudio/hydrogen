fn main() -> Int {
    let parts = "a,b,c".split(",")
    println("{} {} {} {}", parts.len(), parts, parts[0], parts[2])
    println("{} {}", "abc".split("").len(), "abc".split(""))
    println("{}", "a--b--c".split("--"))
    println("{}", "abc".split("x"))
    println("{}", "".split(","))
    println("{} {} {}", "abc".chars().len(), "abc".chars(), "".chars().len())
    println("{} {} {}", "banana".replace("na", "NA"), "aaa".replace("a", "bb"), "abc".replace("", "X"))
    println("{} {} {} {}", "ab".repeat(3), "ab".repeat(0), "".repeat(5), "x".repeat(1))
    let ints = ["42", "  -17  ", "+8", "0", "007", "9223372036854775807", "-9223372036854775808", "9223372036854775808", "-9223372036854775809", "12x", "x12", "", "   ", "1 2", "0x10"]
    for s in ints {
        println("int[{}]={}", s, s.parse_int())
    }
    let floats = ["3.5", "  -2.25e2 ", "1e3", ".5", "5.", "inf", "-inf", "infinity", "NaN", "nan", "0x1.8p1", "1e999", "1e-999", "abc", "", "1.2.3", "+0.0", "-0.0"]
    for s in floats {
        println("float[{}]={}", s, s.parse_float())
    }
    0
}
