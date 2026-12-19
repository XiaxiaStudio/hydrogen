// Condvar.wait on a guard whose mutex is not held by this thread panics inside
// the unlock step ("cannot unlock a Mutex not held by this thread").
fn main() {
    let m = Mutex::new(0)
    let cv = Condvar::new()
    let g = m.lock()
    println("locked={}", g.get())
    g.unlock()
    let _g2 = cv.wait(g)
    println("unreachable")
}
