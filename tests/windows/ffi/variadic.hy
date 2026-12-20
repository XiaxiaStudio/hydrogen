extern "C" fn snprintf(buf: Int, n: Int, fmt: String) -> Int;

fn main() {
    println("{}", snprintf(0, 0, "x"))
}
