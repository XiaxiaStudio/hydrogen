// Condvar waiter sets: notify_all releases every waiter on a predicate, and
// notify_one wakes exactly one of three waiters per token.
fn main() {
    let m = Mutex::new(0)
    let cv = Condvar::new()
    let ready: Channel<Int> = channel()
    let res: Channel<Int> = channel()
    var hs: Array<JoinHandle> = []
    for i in 0..5 {
        hs.push(spawn(|| {
                var g = m.lock()
                ready.send(1)
                while g.get() == 0 {
                    g = cv.wait(g)
                }
                let v = g.get()
                g.unlock()
                res.send(v)
            }))
    }
    for i in 0..5 {
        let _r = ready.recv()
    }
    var g = m.lock()
    g.set(7)
    g.unlock()
    cv.notify_all()
    var seen = 0
    for i in 0..5 { seen += res.recv() }
    for h in hs { h.join() }
    println("all_seen={}", seen)

    let m2 = Mutex::new(0)
    let cv2 = Condvar::new()
    let ready2: Channel<Int> = channel()
    let got2: Channel<Int> = channel()
    var hs2: Array<JoinHandle> = []
    for i in 0..3 {
        hs2.push(spawn(|| {
                var g = m2.lock()
                ready2.send(1)
                while g.get() == 0 {
                    g = cv2.wait(g)
                }
                let v = g.get()
                g.set(v - 1)
                g.unlock()
                got2.send(1)
            }))
    }
    for i in 0..3 {
        let _r = ready2.recv()
    }
    var mg = m2.lock()
    var one = 0
    for i in 0..3 {
        mg.set(1)
        mg.unlock()
        cv2.notify_one()
        let _g = got2.recv()
        one += 1
        mg = m2.lock()
    }
    mg.unlock()
    for h in hs2 { h.join() }
    println("one_each={} remaining={}", one, got2.len())

    // Two condvars on one mutex: notifying the wrong condvar wakes nobody
    // (the waiter keeps waiting until its own condvar is notified).
    let m3 = Mutex::new(0)
    let cv3a = Condvar::new()
    let cv3b = Condvar::new()
    let ready3: Channel<Int> = channel()
    let got3: Channel<Int> = channel()
    let t3 = spawn(|| {
            var g = m3.lock()
            ready3.send(1)
            while g.get() == 0 {
                g = cv3b.wait(g)
            }
            let v = g.get()
            g.unlock()
            got3.send(v)
        })
    let _r3 = ready3.recv()
    let mg3 = m3.lock()
    mg3.unlock()
    cv3a.notify_all()
    sleep_ms(20)
    println("wrong_cv={}", got3.len() == 0)
    var mg3b = m3.lock()
    mg3b.set(9)
    mg3b.unlock()
    cv3b.notify_all()
    let v3 = got3.recv()
    t3.join()
    println("right_cv={}", v3)
}
