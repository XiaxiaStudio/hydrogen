#[link_name = "hf_not_defined"]
extern "C" fn mapped(x: Int) -> Int;

fn main() {
    println("{}", mapped(1))
}
