// Once across many threads plus Once handles held in a struct, captured by a
// shared closure, and independent Once cells.
struct Init {
    once: Once,
    count: Mutex<Int>,
}

fn main() {
    let once = Once::new()
    let counter = Mutex::new(0)
    let seen: Channel<Int> = channel()
    println("fresh={}", once.is_done())
    var handles: Array<JoinHandle> = []
    for i in 0..24 {
        handles.push(spawn(|| {
                once.call_once(|| {
                    sleep_ms(10)
                    let _r = counter.with(|v| v + 1)
                })
                seen.send(counter.with(|v| v))
            }))
    }
    var observed = 0
    var sum = 0
    for i in 0..24 {
        let v = seen.recv()
        observed += 1
        sum += v
    }
    for h in handles { h.join() }
    println("done={} observed={} sum={} count={}", once.is_done(), observed, sum,
        counter.with(|v| v))
    once.call_once(|| {
            let _r = counter.with(|v| v + 100)
        })
    println("again={} count={}", once.is_done(), counter.with(|v| v))

    let st = Init { once: Once::new(), count: Mutex::new(0) }
    let st2 = st
    let run: fn () -> Unit = || {
        st2.once.call_once(|| {
                sleep_ms(5)
                let _r = st2.count.with(|v| v + 1)
            })
    }
    var hs2: Array<JoinHandle> = []
    for i in 0..8 {
        hs2.push(spawn(run))
    }
    for h in hs2 { h.join() }
    println("struct_done={} count={}", st.once.is_done(), st.count.with(|v| v))

    let a = Once::new()
    let b = Once::new()
    a.call_once(|| {
            let _r = counter.with(|v| v + 1000)
        })
    b.call_once(|| {
            let _r = counter.with(|v| v + 2000)
        })
    b.call_once(|| {
            let _r = counter.with(|v| v + 4000)
        })
    println("independent={} {} count={}", a.is_done(), b.is_done(), counter.with(|v| v))
}
