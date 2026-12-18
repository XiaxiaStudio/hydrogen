// 探针：字符串核心语义（拼接/比较/转义/Unicode 字节/format/str/合法 int 解析）
fn nothing() {}

fn main() {
    let a = "Hello"
    let b = " Hydrogen"
    println("{}", a + b)
    println("{} {} {} {}", len(a + b), (a + b).len(), (a + b).is_empty(), "".is_empty())
    println("cmp={} {} {} {} {}", "abc" < "abd", "abc" == "abc", "b" > "a", "abc" < "ab", "ab" < "abc")
    println("esc={}", "tab:\tquote:\"slash:\\")
    println("unicode={} {}", "héllo".len(), "😀".len())
    println("byte_cmp={} {} {}", "é" > "z", "é" == "é", "é" < "z")
    println("fmt={} {{}} {}", format("x={} y={} z={}", 1, "two", false), 9)
    println("strs={} {} {} {}", str(0), str(-7), str(true), str("s"))
    println("intparse={} {} {}", int(" 42"), int("+7"), int("-0"))
    println("empty_ok={} unit={} fmt_unit={}", format(""), nothing(), format("{}", nothing()))
    println("{} {}", format("braces {{}}"), format("{}", "done"))
}
