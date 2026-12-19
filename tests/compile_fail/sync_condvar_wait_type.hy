fn main() {
    let m = Mutex::new(0)
    let cv = Condvar::new()
    let g = m.lock()
    let r = cv.wait(5)
}
