#[link_name = "strlen"]
#[link_name = "abs"]
extern "C" fn mapped(s: String) -> Int;

fn main() {
    println("{}", mapped("x"))
}
