fn main() {
    let a = "Hello"
    let b = " Hydrogen"
    let c = a + b
    println("{}", c)
    println("{} {}", len(c), c.len())
    println("{} {}", c == "Hello Hydrogen", c != "other")
    println("{} {} {}", "abc" < "abd", "abc" == "abc", "b" > "a")
    println("{} {}", "a" <= "a", "b" >= "c")
    println("{} {}", c.is_empty(), "".is_empty())
    println("str={} bool={} int={}", str(42), str(true), str(-7))
    println("{} {}", str(9223372036854775807), str(-9223372036854775807 - 1))
    let n = int("123") + int("-23")
    println("n={}", n)
    println("{} {} {}", int("-9223372036854775808"), int("+7"), int("0"))
    println("{}", format("x={} y={} z={}", 1, "two", false))
    println("{}", format("plain"))
    println("braces {{}} and {}", 9)
    println("percent 100% {}", 1)
    let d = "added " + str(5)
    println("{}", d)
    println("{}", c.slice(0, 5))
    println("{}", c.slice(-3, 100))
    println("{}", c.slice(5, 2))
    let s = "abc"
    println("{} {} {}", s.len(), s.slice(1, 3), s.is_empty())
    let esc = "tab:\there\nquote:\" end"
    println("{}", esc)
    println("{}", len(""))
}
