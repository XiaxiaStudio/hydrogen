// A guard handed to another thread cannot unlock the mutex: the owner id is
// the calling thread, so the worker's unlock panics and join() re-raises it
// on the main thread.
fn main() {
    let m = Mutex::new(1)
    let g = m.lock()
    println("held={}", g.get())
    let t = spawn(|| {
            g.unlock()
        })
    t.join()
    println("unreachable")
}
