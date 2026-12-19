fn main() {
    let o = Option::Some(1)
    let x: Int = if let Option::Some(v) = o { v }
    println("{}", x)
}
