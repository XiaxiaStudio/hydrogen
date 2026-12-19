// Same-thread write() while already holding the write lock panics.
fn main() {
    let rw = RwLock::new(2)
    let w = rw.write()
    println("write={}", w.get())
    let w2 = rw.write()
    println("{}", w2.get())
}
