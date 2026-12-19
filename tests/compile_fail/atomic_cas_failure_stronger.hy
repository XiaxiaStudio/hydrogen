// The failure ordering cannot be stronger than the success ordering.
fn main() {
    let a = AtomicU32::new(1)
    let r = a.compare_exchange(1, 2, Ordering::Acquire, Ordering::SeqCst)
}
