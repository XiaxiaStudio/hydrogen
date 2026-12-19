fn main() {
    let once = Once::new()
    let counter = Mutex::new(0)
    let seen: Channel<Int> = channel()
    println("fresh={}", once.is_done())
    var handles: Array<JoinHandle> = []
    for i in 0..12 {
        handles.push(spawn(|| {
                once.call_once(|| {
                    sleep_ms(15)
                    let _r = counter.with(|v| v + 1)
                })
                let now = counter.with(|v| v)
                seen.send(now)
            }))
    }
    var observed = 0
    var sum = 0
    for i in 0..12 {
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

    let other = Once::new()
    other.call_once(|| {
            let _r = counter.with(|v| v + 5)
        })
    other.call_once(|| {
            let _r = counter.with(|v| v + 500)
        })
    println("other={} count={}", other.is_done(), counter.with(|v| v))
}
