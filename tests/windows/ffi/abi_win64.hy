extern "win64" fn strlen(s: String) -> Int;

fn main() {
    println("{}", strlen("x"))
}
