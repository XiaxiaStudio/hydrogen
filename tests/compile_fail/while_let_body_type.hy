fn main() {
    var o: Option<Int> = Option::Some(1)
    while let Option::Some(v) = o {
        v
    }
}
