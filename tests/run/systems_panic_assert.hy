// A failing assert() is a runtime panic: it routes to #[panic_handler] with
// the "assertion failed" message, and the handler's exit code is the process
// exit code (the default "panic: assertion failed" + 101 is suppressed).
#[panic_handler]
fn on_panic(msg: String) -> Never {
    eprintln("abort route: {}", msg)
    exit(11)
}

fn main() {
    println("checking")
    let ok = 1 + 1 == 3
    assert(ok)
    println("unreachable")
}
