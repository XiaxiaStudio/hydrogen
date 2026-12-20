// Dynamic Ordering values are validated at runtime: a compare_exchange
// failure ordering of Release is rejected (exit 101).
fn main() {
    let a = AtomicU32::new(1)
    let bad: Ordering = Ordering::Release
    let r = a.compare_exchange(1, 2, Ordering::AcqRel, bad)
    match r {
        Result::Ok(v) => { println("ok {}", v) }
        Result::Err(v) => { println("err {}", v) }
    }
}
