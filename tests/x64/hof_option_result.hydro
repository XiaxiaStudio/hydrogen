fn inc(x: Int) -> Int { x + 1 }
fn bang(s: String) -> String { s + "!" }

fn main() {
    let o: Option<Int> = Option::Some(5)
    let n: Option<Int> = Option::None
    println("{} {}", o.map(|x| x * 2), n.map(|x| x * 2))
    println("{} {}", o.map(inc), n.map(inc))
    println("{} {}", o.and_then(|x| Option::Some(x + 1)), o.and_then(|x| {
            let z: Option<Int> = Option::None
            z
        }))
    println("{} {}", n.and_then(|x| Option::Some(x + 1)), o.map(|x| x.to_float() + 1.5))
    println("{} {}", n.unwrap_or(9), o.unwrap_or(9))

    // Result map / map_err with closures and named functions.
    let r: Result<Int, String> = Result::Ok(5)
    let er: Result<Int, String> = Result::Err("bad")
    println("{} {}", r.map(|x| x + 1), er.map(|x| x + 1))
    println("{} {}", r.map(inc), er.map(inc))
    println("{} {}", r.map_err(|s| "E:" + s), er.map_err(|s| "E:" + s))
    println("{} {}", r.map_err(bang), er.map_err(bang))
    let re: Result<Int, Int> = Result::Err(4)
    println("{}", re.map_err(|e| e * 10))

    // Float and aggregate payloads; mapped values are independent copies.
    let of: Option<Float> = Option::Some(2.5)
    println("{} {}", of.map(|x| x * 2.0), of.map(|x| x.to_int()))
    let oa: Option<Array<Int>> = Option::Some( [1, 2])
    let ob = oa.map(|v| {
            var c = v
            c.push(3)
            c
        })
    println("{} {} {}", oa.unwrap(), ob.unwrap(), oa.unwrap().len())
    let os: Option<String> = Option::Some("hi")
    println("{} {}", os.map(|s| s + "!"), os.and_then(|s| Option::Some(s.len())))
    let ro: Result<Option<Int>, String> = Result::Ok(Option::Some(1))
    println("{}", ro.map(|x| x.unwrap() + 1))
    let rs: Result<String, String> = Result::Ok("ok")
    println("{} {}", rs.map(|s| s + "!"), rs.map_err(|s| s + "?"))

    // Option/Result methods keep clones when propagating the untouched side.
    let ra: Result<Array<Int>, Array<Int>> = Result::Err( [1])
    let mapped = ra.map_err(|e| {
            var c = e
            c.push(2)
            c
        })
    println("{} {}", ra, mapped)
    let ra2: Result<Array<Int>, Array<Int>> = Result::Ok( [3])
    let mapped2 = ra2.map_err(|e| e)
    println("{} {}", ra2, mapped2)
    let ok_arr: Result<Array<Int>, String> = Result::Ok( [7])
    let mapped3 = ok_arr.map(|v| v.len())
    println("{} {}", ok_arr, mapped3)

    // Nested closures and captures inside map/and_then.
    let k = 100
    let add_k = |x: Int| x + k
    let nested = o.and_then(|x| Option::Some(x).map(add_k))
    println("{}", nested)
    let with_capture = o.map(|x| {
            let f = |y: Int| y * k
            f(x)
        })
    println("{}", with_capture)

    // `?` inside a lambda returning Option/Result.
    let qf: fn (Option<Int>) -> Option<Int> = |v| {
        let x = v?
        Option::Some(x * 3)
    }
    println("{} {}", qf(Option::Some(4)), qf(Option::None))
    let rf: fn (Result<Int, String>) -> Result<Int, String> = |v| {
        let x = v?
        Result::Ok(x + 1)
    }
    println("{} {}", rf(Result::Ok(4)), rf(Result::Err("no")))

    // map producing closures.
    let fc: Option<fn (Int) -> Int> = Option::Some(5).map(|x| |y: Int| x + y)
    println("{}", fc.unwrap()(10))
    let okr: Result<Int, String> = Result::Ok(7)
    let rc: Result<fn (Int) -> Int, String> = okr.map(|x| |y: Int| x - y)
    println("{}", rc.unwrap()(2))
}
