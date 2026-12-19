fn main() {
    let h = spawn(|| {
            panic("thread boom")
        })
    h.join()
}
