fn bump(m: Mutex<Int>, n: Int) {
    for i in 0..n {
        let _v = m.with(|v| v + 1)
    }
}

fn main() {
    let m = Mutex::new(0)
    let done: Channel<Int> = channel()
    var handles: Array<JoinHandle> = []
    for w in 0..6 {
        let id = w
        handles.push(spawn(|| {
                bump(m, 200)
                var g = m.lock()
                let v = g.get()
                g.set(v + 10)
                g.unlock()
                done.send(id)
            }))
    }
    bump(m, 300)
    var notified = 0
    for i in 0..6 {
        let id = done.recv()
        notified += 1
    }
    for h in handles { h.join() }
    println("workers={} counter={}", notified, m.with(|v| v))

    var g = m.lock()
    println("try_while_locked={} {}", m.try_lock().is_none(), m.try_lock().is_none())
    g.set(g.get() + 1)
    println("guard={}", g.get())
    g.unlock()
    let tried = m.try_lock()
    println("try_after={}", tried.is_some())
    var tg = tried.unwrap()
    tg.set(tg.get() * 2)
    tg.unlock()
    println("doubled={}", m.with(|v| v))

    let alias = m
    let newv = alias.with(|v| v + 5)
    println("alias={} returned={}", m.with(|v| v), newv)

    let mf: Mutex<Float> = Mutex::new(1.5)
    let mv = mf.with(|v| v * 2.0)
    var gf = mf.lock()
    let fv = gf.get()
    gf.set(fv + 0.25)
    gf.unlock()
    println("float={} returned={} now={}", fv, mv, mf.with(|v| v))

    let ma = Mutex::new( [1, 2])
    var ga = ma.lock()
    var arr = ga.get()
    arr.push(3)
    ga.set(arr)
    ga.unlock()
    let arr2 = ma.with(|a| {
            var b = a
            b.push(4)
            b
        })
    println("array={} returned={}", ma.with(|a| a), arr2)
}
