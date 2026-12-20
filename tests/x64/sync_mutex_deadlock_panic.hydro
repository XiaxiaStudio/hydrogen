fn main() {
    let m = Mutex::new(1)
    let g = m.lock()
    println("locked={}", g.get())
    let g2 = m.lock()
    println("{}", g2.get())
}
