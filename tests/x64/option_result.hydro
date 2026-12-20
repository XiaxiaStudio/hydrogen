// Option/Result built-in enum forms: constructors, equality, payload
// cloning, and the built-in methods that do not need function values
// (is_some/is_none/is_ok/is_err, unwrap, unwrap_err, unwrap_or, expect).
struct Point { x: Int, y: Int }

fn main() {
    let some = Option::Some(4)
    let none: Option<Int> = Option::None
    let other = Option::Some(6)
    println("{} {} {}", some.is_some(), some.is_none(), none.is_some())
    println("{} {}", none.is_none(), other.is_none())
    println("{} {} {}", some.unwrap(), none.unwrap_or(99), some.unwrap_or(99))
    println("{} {}", some.expect("need some"), other.expect("need some"))
    println("{} {} {}", some == Option::Some(4), some == none, some != other)

    let ok: Result<Int, String> = Result::Ok(8)
    let err: Result<Int, String> = Result::Err("bad")
    let ok2: Result<Int, String> = Result::Ok(9)
    println("{} {} {} {}", ok.is_ok(), ok.is_err(), err.is_ok(), err.is_err())
    println("{} {} {}", ok.unwrap(), err.unwrap_or(77), ok.unwrap_or(77))
    println("{} {}", ok.expect("want ok"), err.unwrap_err())
    println("{} {} {}", ok == Result::Ok(8), err == Result::Err("bad"), ok == err)
    println("{} {}", ok == ok2, err == Result::Err("other"))

    let of: Option<Float> = Option::Some(1.5)
    let ofn: Option<Float> = Option::None
    println("{} {} {}", of.is_some(), of.unwrap() == 1.5, ofn.unwrap_or(2.5) == 2.5)
    let rf: Result<Float, Int> = Result::Ok(2.25)
    let rfe: Result<Float, Int> = Result::Err(7)
    println("{} {} {}", rf.unwrap() == 2.25, rfe.unwrap_err(), rfe.is_err())

    // Option payload arrays/structs are cloned at construction and on escape
    // from unwrap/unwrap_or.
    var arr = [1, 2]
    var opt = Option::Some(arr)
    arr.push(3)
    match opt {
        Option::Some(a) => println("opt payload len {}", a.len()),
        Option::None => println("opt none"),
    }
    var got = opt.unwrap()
    got.push(4)
    let opt_copy = opt
    match opt_copy {
        Option::Some(a) => println("after unwrap {} {}", a.len(), got.len()),
        Option::None => println("none"),
    }
    let def: Option<Array<Int>> = Option::None
    var d = def.unwrap_or( [7, 8])
    d.push(9)
    println("{} {}", d.len(), def.is_none())

    let p: Option<Point> = Option::Some(Point { x: 2, y: 3 })
    let up = p.unwrap()
    let np: Option<Point> = Option::None
    let dp = np.unwrap_or(Point { x: 4, y: 5 })
    println("{} {} {}", up.x + up.y, dp.x, dp.y)

    let re: Result<Int, Array<Int>> = Result::Err( [1, 2])
    var errs = re.unwrap_err()
    errs.push(3)
    match re {
        Result::Err(a) => println("err payload {} {}", a.len(), errs.len()),
        Result::Ok(v) => println("ok {}", v),
    }
    let rp: Result<Point, String> = Result::Ok(Point { x: 6, y: 7 })
    let rpe: Result<Point, String> = Result::Err("no point")
    let uq = rp.unwrap()
    println("{} {} {}", uq.x, uq.y, rpe.is_err())

    let empty: Option<Int> = Option::None
    println("{}", empty.unwrap_or(0))
}
