fn change<T>(m: Mutex<T>, v: T) {
    var g = m.lock()
    g.set(v)
    g.unlock()
}

fn main() {
    let m = Mutex::new(0)
    change(m, 5)
    change(m, "x")
}
