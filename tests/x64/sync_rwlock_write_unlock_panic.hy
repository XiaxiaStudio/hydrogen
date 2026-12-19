// Releasing a write guard twice panics: the owner was cleared by the first unlock.
fn main() {
    let rw = RwLock::new(4)
    let w = rw.write()
    println("write={}", w.get())
    w.unlock()
    w.unlock()
    println("unreachable")
}
