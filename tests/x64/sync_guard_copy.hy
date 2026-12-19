// Guard handles are copies of the lock pointer: copying a guard never locks
// again, guards passed to functions / stored in arrays unlock the same cell,
// and a stale copy is a plain pointer.
struct Point {
    x: Int,
    y: Int,
}

fn finish(g: MutexGuard<Int>) {
    g.unlock()
}

fn read_guard(g: MutexGuard<Int>) -> Int {
    g.get()
}

fn lock_it(m: Mutex<Int>) -> MutexGuard<Int> {
    m.lock()
}

fn read_it(rw: RwLock<String>) -> RwReadGuard<String> {
    rw.read()
}

fn main() {
    let m = Mutex::new(Point { x: 1, y: 2 })
    let alias = m
    var g = m.lock()
    var gcopy = g
    var p = g.get()
    p.x = 10
    gcopy.set(p)
    println("copy_sees={} orig_sees={}", gcopy.get(), g.get())
    let g2 = g
    g2.unlock()
    let g3 = alias.lock()
    println("relock={}", g3.get())
    g3.unlock()

    let mi = Mutex::new(5)
    let gi = mi.lock()
    println("read={}", read_guard(gi))
    let gicopy = gi
    finish(gicopy)
    var g4 = mi.lock()
    g4.set(g4.get() + 1)
    g4.unlock()
    println("after_finish={}", mi.with(|v| v))

    let ma = Mutex::new(7)
    let ga = ma.lock()
    let arr: Array<MutexGuard<Int>> = [ga]
    let held = arr[0].get()
    println("arr_guard={}", held)
    arr[0].unlock()
    let gb = ma.lock()
    println("arr_relock={}", gb.get())
    gb.unlock()

    // Guards can be returned from functions; the handle is still the lock.
    let mr = Mutex::new(41)
    var gr = lock_it(mr)
    gr.set(gr.get() + 1)
    gr.unlock()
    println("ret_guard={}", mr.with(|v| v))
    let rws: RwLock<String> = RwLock::new("abc")
    let rg = read_it(rws)
    println("ret_rguard={}", rg.get())
    rg.unlock()
}
