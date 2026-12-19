fn main() {
    let o: Option<Int> = Option::Some(5)
    if let Option::Some(v) = o {
        println("ok")
    } else {
        println("{}", v)
    }
}
