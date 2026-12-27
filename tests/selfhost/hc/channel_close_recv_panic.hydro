fn main() {
    let ch: Channel<Int> = channel(1)
    let ctrl: Channel<String> = channel()
    let h = spawn(|| {
            ctrl.send("ready")
            let v = ch.recv()
            println("worker got {}", v)
        })
    let msg = ctrl.recv()
    println("ready={}", msg)
    sleep_ms(20)
    ch.close()
    h.join()
    println("unreachable")
}
