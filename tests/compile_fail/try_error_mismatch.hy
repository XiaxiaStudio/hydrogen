fn f(r: Result<Int, String>) -> Result<Int, Int> { let x = r?; Result::Ok(x) }
fn main() {}
