// 探针：JSON 最短往返浮点（to_chars 风格）、-0.0、整数值 .0、非有限→null、解析/相等
fn show(tag: String, v: Float) {
    let j = json_float(v)
    let s = json_stringify(j)
    let rt = match json_parse(s) {
        Result::Ok(x) => x == j,
        Result::Err(_) => false,
    }
    println("{}: {} rt={}", tag, s, rt)
}

fn main() {
    show("zero", 0.0)
    show("nzero",-0.0)
    show("one", 1.0)
    show("half", 1.5)
    show("tenth", 0.1)
    show("third", 1.0 / 3.0)
    show("sum", 0.1 + 0.2)
    show("big", 1e20)
    show("small", 1e-5)
    show("tiny", 1e-7)
    show("prec", 1.2345678901234567)
    show("pi", PI)
    show("intf", 3.0)
    show("nan", 0.0 / 0.0)
    show("inf", 1.0 / 0.0)
    show("ninf",-1.0 / 0.0)
    let arr = json_array( [json_float(0.1), json_float(1e20), json_float(-0.0), json_float(2.0)])
    println("arr={}", arr)
    println("parse={} {} {}", json_parse("1.2345678901234567"), json_parse("1e20"), json_parse("-0.0"))
    println("sub={} {}", json_parse("5e-324"), json_parse("1e-400"))
    println("eq={} {}", match json_parse("1.5") { Result::Ok(j) => j == json_float(1.5), Result::Err(_) => false }, match json_parse("15e-1") { Result::Ok(j) => j == json_float(1.5), Result::Err(_) => false })
}
