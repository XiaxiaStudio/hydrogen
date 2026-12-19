fn main() {
    let xs: Array<Int> = [1, 2]
    match xs {
        [x,..x] => println("{}", x),
        _ => {}
    }
}
