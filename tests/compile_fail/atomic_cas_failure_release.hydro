// The failure ordering of compare_exchange cannot be Release or AcqRel.
fn main() {
    let a = AtomicU32::new(1)
    let r = a.compare_exchange(1, 2, Ordering::AcqRel, Ordering::Release)
}
