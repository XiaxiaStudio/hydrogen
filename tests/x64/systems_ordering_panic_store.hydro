// Dynamic Ordering values are validated at runtime: storing with a runtime
// Acquire ordering panics with the stable message (exit 101).
fn main() {
    let a = AtomicU32::new(1)
    let o: Ordering = Ordering::Acquire
    a.store(2, o)
    println("unreachable")
}
