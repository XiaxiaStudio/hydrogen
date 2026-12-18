fn parse_div(a: String, b: String) -> Result<Int, String> {
    let x = match a.parse_int() {
        Option::Some(v) => v,
        Option::None => { return Result::Err("bad a") },
    }
    let y = match b.parse_int() {
        Option::Some(v) => v,
        Option::None => { return Result::Err("bad b") },
    }
    if y == 0 { return Result::Err("divide by zero") }
    Result::Ok(x / y)
}

fn compute(a: String, b: String) -> Result<Int, String> {
    let q = parse_div(a, b)?
    Result::Ok(q + 1)
}

fn first_plus(arr: Array<Int>) -> Option<Int> {
    let x = arr.first()?
    Option::Some(x + 1)
}

fn main() -> Int {
    println("{} {} {}", compute("12", "3"), compute("x", "3"), compute("1", "0"))
    println("{} {}", first_plus( [10, 20]), first_plus( []))
    let o = Option::Some(21)
    let none_int: Option<Int> = Option::None
    println("opt map={} and_then={} unwrap_or={}",
        o.map(|x| x * 2), o.and_then(|x| Option::Some(x + 1)), none_int.unwrap_or(99))
    let r: Result<Int, String> = Result::Ok(5)
    let e: Result<Int, String> = Result::Err("bad")
    println("res map={} map_err={} unwrap_or={}", r.map(|x| x + 1),
        e.map_err(|s| "E:" + s), e.unwrap_or(-1))
    let f: fn (Option<Int>) -> Option<Int> = |v| {
        let x = v?
        Option::Some(x * 3)
    }
    println("lambda try={} {}", f(Option::Some(4)), f(Option::None))
    println("{} {}", o.expect("oops"), Option::Some(7).is_some())
    match e {
        Result::Ok(v) => println("ok {}", v),
        Result::Err(msg) => println("err {}", msg),
    }
    0
}
