// The `?` operator on Option and Result: early return of None/Err, success
// payload extraction with value cloning, propagation through nested calls,
// blocks, match arms and loops.
struct Point { x: Int, y: Int }

fn opt_add(a: Option<Int>, b: Option<Int>) -> Option<Int> {
    let x = a?
    let y = b?
    Option::Some(x + y)
}

fn opt_chain(o: Option<Int>) -> Option<Point> {
    let x = o?
    let y = Option::Some(x * 2)?
    Option::Some(Point { x: x, y: y })
}

fn opt_float(o: Option<Float>) -> Option<Float> {
    let x = o?
    Option::Some(x + 0.5)
}

fn opt_payload_clone(o: Option<Array<Int>>) -> Option<Int> {
    var arr = o?
    arr.push(4)
    match o {
        Option::Some(a) => Option::Some(a.len()),
        Option::None => Option::None,
    }
}

fn res_div(a: Int, b: Int) -> Result<Int, String> {
    if b == 0 {
        Result::Err("div0")
    } else {
        Result::Ok(a / b)
    }
}

fn res_chain(a: Int, b: Int) -> Result<Int, String> {
    let x = res_div(a, b)?
    let y = res_div(x + 2, 2)?
    Result::Ok(y * 10)
}

fn res_point(o: Result<Point, String>) -> Result<Int, String> {
    let p = o?
    Result::Ok(p.x + p.y)
}

fn res_sum(a: Int, b: Int) -> Result<Int, String> {
    match a {
        0 => Result::Err("zero a"),
        _ => {
            let x = res_div(a, b)?
            Result::Ok(x + 1)
        },
    }
}

fn res_err_clone() -> Result<Int, Array<Int>> {
    var errs = [1, 2]
    let r: Result<Int, Array<Int>> = Result::Err(errs)
    errs.push(3)
    let v = r?
    Result::Ok(v)
}

fn sum_opt_inputs(inputs: Array<Int>) -> Option<Int> {
    var total = 0
    var i = 0
    while i < inputs.len() {
        let o: Option<Int> = if inputs[i] >= 0 {
            Option::Some(inputs[i])
        } else {
            Option::None
        }
        let v = o?
        total += v
        i += 1
    }
    Option::Some(total)
}

fn main() {
    let o4 = Option::Some(4)
    let o6 = Option::Some(6)
    let on: Option<Int> = Option::None
    println("{} {}", opt_add(o4, o6) == Option::Some(10), opt_add(o4, on) == Option::None)
    let op = opt_chain(o4)
    let opn = opt_chain(on)
    match op {
        Option::Some(p) => println("chain {} {}", p.x, p.y),
        Option::None => println("chain none"),
    }
    println("{}", opn == Option::None)

    let of: Option<Float> = Option::Some(1.5)
    let ofn: Option<Float> = Option::None
    println("{} {}", opt_float(of).unwrap() == 2.0, opt_float(ofn) == Option::None)

    let oa: Option<Array<Int>> = Option::Some( [1, 2])
    println("{} {}", opt_payload_clone(oa) == Option::Some(2), opt_payload_clone(Option::None) == Option::None)

    println("{} {}", res_chain(8, 2) == Result::Ok(30), res_chain(8, 0) == Result::Err("div0"))
    match res_chain(8, 2) {
        Result::Ok(v) => println("rchain ok {}", v),
        Result::Err(e) => println("rchain err {}", e),
    }
    match res_chain(8, 0) {
        Result::Ok(v) => println("rchain ok {}", v),
        Result::Err(e) => println("rchain err {}", e),
    }
    println("{} {}", res_point(Result::Ok(Point { x: 3, y: 4 })) == Result::Ok(7), res_point(Result::Err("bad")) == Result::Err("bad"))
    println("{} {} {}", res_sum(0, 2) == Result::Err("zero a"), res_sum(6, 2) == Result::Ok(4), res_sum(6, 0) == Result::Err("div0"))
    match res_err_clone() {
        Result::Ok(v) => println("errclone ok {}", v),
        Result::Err(a) => println("errclone {} {}", a.len(), a[0]),
    }
    println("{} {}", sum_opt_inputs( [1, 2, 3]) == Option::Some(6), sum_opt_inputs( [1,-2, 3]) == Option::None)
    println("{}", sum_opt_inputs( [10, 20, 30]).unwrap())
}
