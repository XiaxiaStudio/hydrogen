fn f(o: Option<Option<Int>>) -> Int { match o { Option::Some(Option::Some(x)) => x, Option::None => -1 } }
fn main() {}
