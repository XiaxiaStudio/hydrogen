// compare_exchange / compare_exchange_weak return Result<T, T>: Ok(previous)
// on success, Err(actual) on failure. CAS loops build lock-free counters.
fn main() {
    let a = AtomicU32::new(10)
    let r1 = a.compare_exchange(10, 20, Ordering::AcqRel, Ordering::Acquire)
    match r1 {
        Result::Ok(old) => { println("ok old={}", old) }
        Result::Err(cur) => { println("err cur={}", cur) }
    }
    let r2 = a.compare_exchange(10, 30, Ordering::SeqCst, Ordering::Relaxed)
    match r2 {
        Result::Ok(old) => { println("ok old={}", old) }
        Result::Err(cur) => { println("err cur={}", cur) }
    }
    println("a={}", a.load(Ordering::SeqCst))

    // compare_exchange_weak has the same Result contract; this implementation
    // retries the exclusive loop, so it behaves like the strong form.
    let w1 = a.compare_exchange_weak(20, 21, Ordering::Release, Ordering::Relaxed)
    match w1 {
        Result::Ok(old) => { println("weak ok {}", old) }
        Result::Err(cur) => { println("weak err {}", cur) }
    }
    let w2 = a.compare_exchange_weak(20, 22, Ordering::Relaxed, Ordering::Relaxed)
    match w2 {
        Result::Ok(old) => { println("weak ok {}", old) }
        Result::Err(cur) => { println("weak err {}", cur) }
    }
    println("a={}", a.load(Ordering::Relaxed))

    // Spinlock built from compare_exchange(Acquire) / store(Release).
    let lock = AtomicBool::new(false)
    let counter = AtomicUsize::new(0)
    var hs: Array<JoinHandle> = []
    for w in 0..4 {
        hs.push(spawn(|| {
                for i in 0..200 {
                    var locked = false
                    while !locked {
                        let c = lock.compare_exchange(false, true, Ordering::Acquire, Ordering::Relaxed)
                        match c {
                            Result::Ok(v) => { locked = true }
                            Result::Err(v) => {}
                        }
                    }
                    counter.store(counter.load(Ordering::Relaxed) + 1, Ordering::Relaxed)
                    lock.store(false, Ordering::Release)
                }
            }))
    }
    for h in hs { h.join() }
    println("counter={}", counter.load(Ordering::SeqCst))

    // CAS loop directly on the value: increment without a lock.
    let next = AtomicU32::new(0)
    var ws: Array<JoinHandle> = []
    for w in 0..3 {
        ws.push(spawn(|| {
                for i in 0..300 {
                    var done = false
                    while !done {
                        let cur = next.load(Ordering::Relaxed)
                        let r = next.compare_exchange(cur, cur + 1, Ordering::AcqRel, Ordering::Relaxed)
                        match r {
                            Result::Ok(v) => { done = true }
                            Result::Err(v) => {}
                        }
                    }
                }
            }))
    }
    for h in ws { h.join() }
    println("next={}", next.load(Ordering::SeqCst))

    // CAS on the other widths (values are truncated/zero-extended).
    let b = AtomicU8::new(255)
    let rb = b.compare_exchange(255, 300, Ordering::SeqCst, Ordering::SeqCst)
    match rb {
        Result::Ok(old) => { println("u8 ok {} -> {}", old, b.load(Ordering::Relaxed)) }
        Result::Err(cur) => { println("u8 err {}", cur) }
    }
    let rb2 = b.compare_exchange(44, 5, Ordering::AcqRel, Ordering::Acquire)
    match rb2 {
        Result::Ok(old) => { println("u8 ok2 {}", old) }
        Result::Err(cur) => { println("u8 err2 {}", cur) }
    }
    let flag = AtomicBool::new(true)
    let rf = flag.compare_exchange(false, true, Ordering::AcqRel, Ordering::Relaxed)
    match rf {
        Result::Ok(old) => { println("bool ok {}", old) }
        Result::Err(cur) => { println("bool err {}", cur) }
    }
}
