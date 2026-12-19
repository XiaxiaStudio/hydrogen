// A store cannot have Acquire or AcqRel ordering.
fn main() {
    let a = AtomicU32::new(1)
    a.store(2, Ordering::Acquire)
}
