// Same-thread read() while holding the write lock is a detected self-deadlock.
fn main() {
    let rw = RwLock::new(1)
    let w = rw.write()
    println("write={}", w.get())
    let r = rw.read()
    println("{}", r.get())
}
