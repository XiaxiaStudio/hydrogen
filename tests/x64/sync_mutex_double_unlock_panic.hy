// Unlocking a guard copy a second time panics: the copy is the same lock
// handle, and the lock is no longer held by this thread.
fn main() {
    let m = Mutex::new(1)
    let g = m.lock()
    let gcopy = g
    println("held={}", gcopy.get())
    g.unlock()
    gcopy.unlock()
    println("unreachable")
}
