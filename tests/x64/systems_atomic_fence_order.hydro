// fence / compiler_fence and Acquire/Release message passing. A spin flag
// published with Release is observed with Acquire; the payload written before
// the flag must be visible. fence(Release)/fence(Acquire) variants use Relaxed
// accesses plus explicit barriers. Multiple waiters may spin on the same
// AtomicBool; all of them observe the payload and join deterministically.
fn main() {
    // Direct Acquire/Release handshake.
    let payload = AtomicU64::new(0)
    let ready = AtomicBool::new(false)
    let producer = spawn(|| {
            payload.store(1234567890123, Ordering::Relaxed)
            ready.store(true, Ordering::Release)
        })
    while !ready.load(Ordering::Acquire) {}
    println("handshake {} {}", payload.load(Ordering::Relaxed), ready.load(Ordering::Relaxed))
    producer.join()

    // Relaxed accesses plus explicit fence(Release) / fence(Acquire).
    let data2 = AtomicU32::new(0)
    let flag2 = AtomicBool::new(false)
    let maker = spawn(|| {
            data2.store(777, Ordering::Relaxed)
            fence(Ordering::Release)
            flag2.store(true, Ordering::Relaxed)
        })
    while !flag2.load(Ordering::Relaxed) {}
    fence(Ordering::Acquire)
    println("fence handshake {} {}", data2.load(Ordering::Relaxed), flag2.load(Ordering::Relaxed))
    maker.join()

    // Several waiters spin on the same flag; each records one observation.
    let gate = AtomicBool::new(false)
    let body = AtomicUsize::new(0)
    let seen = AtomicUsize::new(0)
    var hs: Array<JoinHandle> = []
    for w in 0..4 {
        hs.push(spawn(|| {
                while !gate.load(Ordering::Acquire) {}
                seen.fetch_add(1, Ordering::Relaxed);
                let v = body.load(Ordering::Relaxed)
                if v == 4242 {
                    seen.fetch_add(100, Ordering::Relaxed);
                }
            }))
    }
    sleep_ms(20)
    body.store(4242, Ordering::Relaxed)
    gate.store(true, Ordering::Release)
    for h in hs { h.join() }
    println("waiters {} {}", seen.load(Ordering::SeqCst), body.load(Ordering::Acquire))

    // fence with every ordering value (direct constants and dynamic values),
    // plus compiler_fence (no machine instruction; validates its argument).
    fence(Ordering::Relaxed)
    fence(Ordering::Acquire)
    fence(Ordering::Release)
    fence(Ordering::AcqRel)
    fence(Ordering::SeqCst)
    compiler_fence(Ordering::Relaxed)
    compiler_fence(Ordering::Acquire)
    compiler_fence(Ordering::Release)
    compiler_fence(Ordering::AcqRel)
    compiler_fence(Ordering::SeqCst)
    let o1: Ordering = Ordering::Release
    let o2: Ordering = Ordering::Acquire
    fence(o1)
    fence(o2)
    compiler_fence(o1)
    println("fences ok")

    // SeqCst RMW across threads: every update is visible after join.
    let shared = AtomicUsize::new(0)
    var ts: Array<JoinHandle> = []
    for w in 0..3 {
        ts.push(spawn(|| {
                for i in 0..100 {
                    shared.fetch_add(1, Ordering::SeqCst);
                }
            }))
    }
    for h in ts { h.join() }
    println("seqcst {}", shared.load(Ordering::SeqCst))
    compiler_fence(Ordering::SeqCst)
}
