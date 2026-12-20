// Windows W2: a worker panic is captured on the worker thread (the process
// keeps running) and re-raised on the main thread by join() (exit code 101).
fn main() {
    let ch: Channel<Int> = channel()
    let h = spawn(|| {
            ch.send(41)
            panic("worker boom")
        })
    println("got={}", ch.recv())
    h.join()
    println("unreachable")
}
