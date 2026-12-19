extern "C" fn strlen(s: String) -> Int;

fn main() {
    println("strlen={}", strlen("hydrogen"))
}
