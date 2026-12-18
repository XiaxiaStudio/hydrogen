// 探针：Option/Result、unwrap_or、match 处理、? 传播、is_some/is_ok
fn parse(s: String) -> Result<Int, String> {
    if s.is_empty() { Result::Err("empty") } else { Result::Ok(int(s)) }
}

fn half_opt(n: Int) -> Option<Int> {
    if n % 2 == 0 { Option::Some(n / 2) } else { Option::None }
}

fn add_after_half(n: Int) -> Option<Int> {
    let q = half_opt(n)?
    Option::Some(q + 1)
}

fn main() {
    let none_o: Option<Int> = Option::None
    let o: Option<Int> = Option::Some(6)
    println("opt={} {} {}", o.is_some(), o.unwrap_or(0), none_o.unwrap_or(-1))
    let r = parse("21")
    println("res={} {}", r.is_ok(), r.unwrap_or(0))
    let e = parse("")
    println("err={} {}", e.is_err(), match e { Result::Ok(v) => v, Result::Err(_) => -1 })
    println("half={} {}", half_opt(8).unwrap_or(-1), add_after_half(8).unwrap_or(-1))
}
