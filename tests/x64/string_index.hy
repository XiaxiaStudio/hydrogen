// String indexing and supported String methods.
struct Named {
    label: String,
}

fn main() {
    let s = "xyz"
    println("idx={} {} {}", s[0], s[1], s[2])
    let i = 1
    println("var_idx={}", s[i])
    println("expr_idx={}", "hello" [1 + 2])
    // Byte semantics: each indexed value is a fresh 1-byte String.
    let e = "é"
    println("len={} b0={} b1={} joined={}", e.len(), e[0].len(), e[1].len(), (e[0] + e[1]) == e)
    println("eq={} {}", s[0] == "x", s[0] == "y")
    let named = Named { label: "abc" }
    println("field={} arr={}", named.label[1], ["ab", "cd"][1][0])
    var acc = ""
    for idx in 0..s.len() {
        acc = acc + s[idx]
    }
    println("acc={}", acc)

    // Supported String methods.
    println("trim=[{}] len={}", "  hi \t\n".trim(), "  hi \t\n".trim().len())
    println("trim_empty=[{}]", " \t\r\n".trim())
    println("contains={} {} {}", "hello".contains("ell"), "hello".contains(""), "hello".contains("z"))
    println("starts={} {} ends={} {}",
        "hello".starts_with("he"), "hello".starts_with("lo"),
        "hello".ends_with("lo"), "hello".ends_with("he"))
    println("case={} {}", "AbC123".to_upper(), "AbC123".to_lower())
    println("chain={}", "  Hello World  ".trim().to_lower().contains("world"))
    println("slice={} snap={}", "abcdef".slice(1, 4), "abc".slice(-3, 99))
}
