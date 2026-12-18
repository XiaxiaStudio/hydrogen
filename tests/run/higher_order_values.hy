fn main() -> Int {
    let arr = [1, 2, 3]
    let fns: Array<fn (Int) -> Int> = arr.map(|x| |y: Int| x + y)
    println("{} {} {}", fns[0](10), fns[1](10), fns[2](10))
    let o: Option<fn (Int) -> Int> = Option::Some(5).map(|x| |y: Int| x * y)
    println("{}", o.unwrap()(4))
    let ok: Result<Int, String> = Result::Ok(7)
    let r: Result<fn (Int) -> Int, String> = ok.map(|x| |y: Int| x - y)
    println("{}", r.unwrap()(2))
    let arr2 = filled_array(|x: Int| x + 100, 2)
    println("{}", arr2[1](5))
    0
}
