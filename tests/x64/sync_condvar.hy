struct Q {
    items: Int,
    done: Bool,
}

fn main() {
    // Producer/consumer: 2 producers add 100 items, 4 consumers take them
    // one at a time using notify_one until done is published with notify_all.
    let qm = Mutex::new(Q { items: 0, done: false })
    let qcv = Condvar::new()
    let counts: Channel<Int> = channel()
    var consumers: Array<JoinHandle> = []
    for c in 0..4 {
        consumers.push(spawn(|| {
                var total = 0
                var g = qm.lock()
                loop {
                    let s = g.get()
                    if s.items > 0 {
                        var ns = s
                        ns.items = ns.items - 1
                        g.set(ns)
                        total += 1
                        g.unlock()
                        qcv.notify_one()
                        g = qm.lock()
                    } else if s.done {
                        break
                    } else {
                        g = qcv.wait(g)
                    }
                }
                g.unlock()
                counts.send(total)
            }))
    }
    var producers: Array<JoinHandle> = []
    for p in 0..2 {
        producers.push(spawn(|| {
                for i in 0..50 {
                    var g = qm.lock()
                    var s = g.get()
                    s.items = s.items + 1
                    g.set(s)
                    g.unlock()
                    qcv.notify_one()
                }
            }))
    }
    for h in producers { h.join() }
    var g = qm.lock()
    var s = g.get()
    s.done = true
    g.set(s)
    g.unlock()
    qcv.notify_all()
    var consumed = 0
    for i in 0..4 { consumed += counts.recv() }
    for h in consumers { h.join() }
    let fg = qm.lock()
    let fs = fg.get()
    fg.unlock()
    println("consumed={} items={} done={}", consumed, fs.items, fs.done)

    // notify_all releases all 8 waiters; each reads the new value.
    let gate = Mutex::new(0)
    let cv2 = Condvar::new()
    let ready: Channel<Int> = channel()
    let results: Channel<Int> = channel()
    var ws: Array<JoinHandle> = []
    for i in 0..8 {
        ws.push(spawn(|| {
                ready.send(1)
                var g = gate.lock()
                while g.get() == 0 {
                    g = cv2.wait(g)
                }
                let v = g.get()
                g.unlock()
                results.send(v)
            }))
    }
    for i in 0..8 {
        let _ready = ready.recv()
    }
    var gg = gate.lock()
    gg.set(7)
    gg.unlock()
    cv2.notify_all()
    for h in ws { h.join() }
    var seen = 0
    for i in 0..8 { seen += results.recv() }
    println("seen={}", seen)

    // notify_one wakes exactly one of three waiters per token.
    let tm = Mutex::new(0)
    let cv3 = Condvar::new()
    let ready3: Channel<Int> = channel()
    let got3: Channel<Int> = channel()
    var ws3: Array<JoinHandle> = []
    for i in 0..3 {
        ws3.push(spawn(|| {
                var g = tm.lock()
                ready3.send(1)
                while g.get() == 0 {
                    g = cv3.wait(g)
                }
                var v = g.get()
                g.set(v - 1)
                g.unlock()
                got3.send(1)
            }))
    }
    for i in 0..3 {
        let _r = ready3.recv()
    }
    // Acquiring the mutex proves all three workers reached cv3.wait (each
    // holds the mutex from lock() until wait releases it inside the wait).
    var mg = tm.lock()
    var one_each = 0
    for i in 0..3 {
        mg.set(1)
        mg.unlock()
        cv3.notify_one()
        let _g = got3.recv()
        one_each += 1
        mg = tm.lock()
    }
    mg.unlock()
    for h in ws3 { h.join() }
    println("one_each={} remaining={}", one_each, got3.len())

    // Duplicate/spurious notifications leave state intact.
    let m3 = Mutex::new(0)
    let cv4 = Condvar::new()
    let t3 = spawn(|| {
            var g = m3.lock()
            g.set(1)
            g.unlock()
            cv4.notify_all()
            cv4.notify_all()
        })
    var g3 = m3.lock()
    while g3.get() == 0 {
        g3 = cv4.wait(g3)
    }
    g3.unlock()
    t3.join()
    println("m3={}", m3.with(|v| v))
}
