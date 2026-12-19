// Multiple concurrent readers with an exclusive writer: readers share the
// lock, a writer blocks until every reader releases, and same-thread read
// guards do not exclude each other.
struct Data {
    readers: Int,
    writes: Int,
}

fn main() {
    let rw = RwLock::new(Data { readers: 0, writes: 0 })
    let ready: Channel<Int> = channel()
    let gate: Channel<Int> = channel()
    let done: Channel<Int> = channel()
    var readers: Array<JoinHandle> = []
    for i in 0..3 {
        readers.push(spawn(|| {
                let r = rw.read()
                ready.send(1)
                let _g = gate.recv()
                let d = r.get()
                if d.writes != 0 { done.send(100) }
                r.unlock()
                done.send(1)
            }))
    }
    for i in 0..3 {
        let _r = ready.recv()
    }
    let started: Channel<Int> = channel()
    let acquired: Channel<Int> = channel()
    let wt = spawn(|| {
            started.send(1)
            var w = rw.write()
            var d = w.get()
            d.writes = d.writes + 1
            d.readers = 1
            w.set(d)
            w.unlock()
            acquired.send(1)
        })
    let _s = started.recv()
    sleep_ms(20)
    println("writer_blocked={} try_write={}", acquired.len() == 0, rw.try_write().is_none())
    for i in 0..3 { gate.send(1) }
    let _a = acquired.recv()
    wt.join()
    for h in readers { h.join() }
    var bad = 0
    for i in 0..3 {
        let v = done.recv()
        if v != 1 { bad = bad + 1 }
    }
    let d = rw.read()
    let fin = d.get()
    d.unlock()
    println("writes={} readers={} bad={}", fin.writes, fin.readers, bad)

    let lock = RwLock::new(7)
    let r1 = lock.read()
    let r2 = lock.read()
    println("two_readers={} still={}", r1.get(), r2.get())
    println("try_write_while_read={}", lock.try_write().is_none())
    r1.unlock()
    println("after_one={}", lock.try_write().is_none())
    r2.unlock()
    var wg = lock.try_write().unwrap()
    wg.set(70)
    wg.unlock()
    let rr = lock.read()
    println("final={}", rr.get())
    rr.unlock()
}
