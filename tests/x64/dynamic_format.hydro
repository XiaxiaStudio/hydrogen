// Runtime format strings (non-literal fmt) on stdout.
fn make_fmt(tag: String) -> String {
    println("eval fmt {}", tag)
    "{}:{}"
}

fn number(n: Int) -> Int {
    println("eval arg {}", n)
    n * 10
}

fn helper() {}

fn main() {
    // Non-literal format: fmt is evaluated first, then arguments left-to-right.
    let f = "x={} y={}"
    println(f, 1, 2)
    // A single argument is printed as a value, never parsed as a format string.
    println(f)
    // Literal format with a dynamic argument value.
    println("{}-{}", f, 3)
    // format() with a runtime format string.
    let s = format(f, 4, 5)
    println("{}", s)
    // Braces: {{ and }} escape; {} consumes the next argument.
    let b = "{{}}={} {{x}}"
    println(b, "z")
    print(b, 1)
    println()
    // Empty dynamic format with no arguments.
    let empty = ""
    println("[{}]", format(empty))
    // Evaluation order: format expression before all arguments.
    let r = format(make_fmt("t"), number(1), number(2))
    println("r={}", r)
    println(make_fmt("p"), number(3), number(4))
    // Every supported argument kind (Int, Bool, String, Unit).
    let kinds = "{} {} {} {}"
    println(kinds, 42, false, "str", helper())
    println("stdout stays clean")
}
