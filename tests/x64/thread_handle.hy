fn main() {
    let h = spawn(|| {
            println("hi")
        })
    h.join()
}
