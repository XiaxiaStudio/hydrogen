// fetch_min/fetch_max and wait/wake are not part of the atomic surface.
fn main() {
    let a = AtomicU32::new(1)
    println("{}", a.fetch_min(2, Ordering::Relaxed))
}
