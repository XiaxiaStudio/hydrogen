// #[panic_handler]: a custom fn(String) -> Never replaces the default
// "panic: <msg>" + exit(101) behavior for explicit panic() calls. The handler
// writes to stdout and exits with its own status; stderr stays empty.
#[panic_handler]
fn on_panic(msg: String) -> Never {
    println("handled: {}", msg)
    exit(9)
}

fn main() {
    println("before")
    panic("custom boom")
}
