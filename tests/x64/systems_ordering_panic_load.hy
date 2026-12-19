// Dynamic Ordering values are validated at runtime: loading with a runtime
// Release ordering panics with the stable message (exit 101).
fn main() {
    let a = AtomicU32::new(1)
    let o: Ordering = Ordering::Release
    let v = a.load(o)
    println("unreachable {}", v)
}
