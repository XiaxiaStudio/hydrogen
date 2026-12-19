// AtomicBool supports load/store/swap/compare_exchange only.
fn main() {
    let b = AtomicBool::new(true)
    println("{}", b.fetch_add(1, Ordering::Relaxed))
}
