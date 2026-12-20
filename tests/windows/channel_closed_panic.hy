// Windows W2: send() on a closed channel panics on the main thread with the
// same message and exit code as Linux x64/ARM64.
fn main() {
    let ch: Channel<Int> = channel()
    ch.close()
    println("closed={}", ch.is_closed())
    ch.send(1)
    println("unreachable")
}
