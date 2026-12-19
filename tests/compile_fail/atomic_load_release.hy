// A load cannot have Release or AcqRel ordering.
fn main() {
    let a = AtomicU32::new(1)
    println("{}", a.load(Ordering::Release))
}
