// Dynamic Ordering values are validated at runtime: a SeqCst failure ordering
// is stronger than an Acquire success ordering (exit 101).
fn main() {
    let a = AtomicU32::new(1)
    let succ: Ordering = Ordering::Acquire
    let fail: Ordering = Ordering::SeqCst
    let r = a.compare_exchange(1, 2, succ, fail)
    match r {
        Result::Ok(v) => { println("ok {}", v) }
        Result::Err(v) => { println("err {}", v) }
    }
}
