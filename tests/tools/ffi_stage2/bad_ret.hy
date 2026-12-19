extern "C" fn sc_is_even(x: Int) -> Int;

fn main() {
    println("{}", sc_is_even(4))
}
