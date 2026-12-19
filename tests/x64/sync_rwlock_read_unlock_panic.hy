// Releasing a read guard twice panics: the second unlock finds the lock free.
fn main() {
    let rw = RwLock::new(3)
    let r = rw.read()
    println("read={}", r.get())
    r.unlock()
    r.unlock()
    println("unreachable")
}
