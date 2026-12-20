#[link_name = ""]
extern "C" fn abs(x: Int) -> Int;

fn main() {
    println("{}", abs(-1))
}
