fn main() {
    let xs: Array<Int> = [1, 2, 3]
    match xs {
        [a,..,..] => println("{}", a),
        _ => {}
    }
}
