// Multi-threaded atomic counters: fetch_add/fetch_sub, CAS spin loop,
// SeqCst fences, Release/Acquire message passing, shared atomic handles in
// structs/closures and an atomic inside a Mutex payload.
struct SharedCounter { hits: AtomicUsize, flag: AtomicBool }

fn main() {
    // fetch_add / fetch_sub counter across 4 threads (each adds 200, subs 50).
    let counter = AtomicUsize::new(0)
    var hs: Array<JoinHandle> = []
    for w in 0..4 {
        hs.push(spawn(|| {
                for i in 0..200 { counter.fetch_add(1, Ordering::Relaxed); }
                for i in 0..50 { counter.fetch_sub(1, Ordering::Release); }
            }))
    }
    for h in hs { h.join() }
    println("counter {}", counter.load(Ordering::SeqCst))

    // CAS spin loop across 3 threads x 150 increments.
    let next = AtomicU32::new(0)
    var cs: Array<JoinHandle> = []
    for w in 0..3 {
        cs.push(spawn(|| {
                for i in 0..150 {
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
    for h in cs { h.join() }
    println("cas {}", next.load(Ordering::SeqCst))

    // SeqCst / Release / Acquire message passing.
    let payload = AtomicU64::new(0)
    let ready = AtomicBool::new(false)
    let producer = spawn(|| {
            payload.store(1234567890123, Ordering::Relaxed)
            fence(Ordering::SeqCst)
            ready.store(true, Ordering::Release)
        })
    while !ready.load(Ordering::Acquire) {}
    fence(Ordering::Acquire)
    println("handshake {} {}", payload.load(Ordering::Relaxed), ready.load(Ordering::Relaxed))
    producer.join()

    // Shared struct with atomic fields across threads; copying shares cells.
    let shared = SharedCounter { hits: AtomicUsize::new(10), flag: AtomicBool::new(false) }
    let shared2 = shared
    let t = spawn(|| {
            shared2.hits.fetch_add(5, Ordering::AcqRel);
            shared2.flag.store(true, Ordering::Release)
            fence(Ordering::SeqCst)
        })
    t.join()
    println("shared {} {} {}", shared.hits.load(Ordering::SeqCst), shared2.hits.load(Ordering::Acquire), shared.flag.load(Ordering::Acquire))

    // SeqCst fetch_add across threads.
    let seq = AtomicUsize::new(0)
    var ss: Array<JoinHandle> = []
    for w in 0..3 {
        ss.push(spawn(|| {
                for i in 0..100 { seq.fetch_add(1, Ordering::SeqCst); }
            }))
    }
    for h in ss { h.join() }
    println("seqcst {}", seq.load(Ordering::SeqCst))

    // Atomic handle stored in a Mutex payload stays shared.
    let mtx = Mutex::new(AtomicU32::new(7))
    let got = mtx.with(|x| {
            x.fetch_add(1, Ordering::Relaxed);
            x
        })
    got.fetch_add(1, Ordering::Relaxed)
    let loaded = mtx.with(|x| x)
    println("mutex {}", loaded.load(Ordering::Relaxed))
}
