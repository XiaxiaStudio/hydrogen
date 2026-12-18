fn parse_div(a: String, b: String) -> Result<Int, String> {
    let x = match a.parse_int() {
        Option::Some(v) => v,
        Option::None => { return Result::Err("bad numerator: " + a) },
    }
    let y = match b.parse_int() {
        Option::Some(v) => v,
        Option::None => { return Result::Err("bad denominator: " + b) },
    }
    if y == 0 { return Result::Err("division by zero") }
    Result::Ok(x / y)
}

fn compute(a: String, b: String) -> Result<Int, String> {
    let q = parse_div(a, b)?
    Result::Ok(q + 1)
}

fn main() {
    for pair in [ ["12", "3"], ["9", "0"], ["x", "2"]] {
        match compute(pair[0], pair[1]) {
            Result::Ok(v) => println("ok: {}", v),
            Result::Err(e) => println("error: {}", e),
        }
    }
}
