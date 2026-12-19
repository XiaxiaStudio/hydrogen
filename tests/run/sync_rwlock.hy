struct Acct {
    a: Int,
    b: Int,
}

fn main() {
    let rw = RwLock::new(Acct { a: 0, b: 0 })
    let bad: Channel<Int> = channel()
    let reader_done: Channel<Int> = channel()
    var handles: Array<JoinHandle> = []
    for w in 0..3 {
        handles.push(spawn(|| {
                for i in 0..150 {
                    var g = rw.write()
                    var c = g.get()
                    c.a = c.a + 1
                    c.b = c.b + 1
                    g.set(c)
                    g.unlock()
                }
            }))
    }
    for r in 0..3 {
        handles.push(spawn(|| {
                for i in 0..200 {
                    let g = rw.read()
                    let c = g.get()
                    if c.a != c.b { bad.send(1) }
                    if c.a < 0 || c.b < 0 { bad.send(2) }
                    g.unlock()
                }
                reader_done.send(1)
            }))
    }
    for h in handles { h.join() }
    let fg = rw.read()
    let fin = fg.get()
    fg.unlock()
    println("a={} b={} bad={} readers={}", fin.a, fin.b, bad.len(), reader_done.len())

    let lock = RwLock::new(10)
    let r1 = lock.try_read()
    let r2 = lock.try_read()
    println("two_readers={} {}", r1.is_some(), r2.is_some())
    println("write_while_read={}", lock.try_write().is_none())
    r1.unwrap().unlock()
    println("write_after_one={}", lock.try_write().is_none())
    r2.unwrap().unlock()
    var wg = lock.try_write().unwrap()
    println("write_got={} read_while_write={} write_while_write={}", wg.get(),
        lock.try_read().is_none(), lock.try_write().is_none())
    let cur = wg.get()
    wg.set(cur + 5)
    wg.unlock()
    let r3 = lock.read()
    println("after_write={}", r3.get())
    r3.unlock()

    let alias = lock
    var ag = alias.write()
    ag.set(7)
    ag.unlock()
    let rg = lock.read()
    println("alias={}", rg.get())
    rg.unlock()
}
