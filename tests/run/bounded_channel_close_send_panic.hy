fn main() {
    let ch: Channel<Int> = channel(1)
    let ctrl: Channel<String> = channel()
    ch.send(1)
    let h = spawn(|| {
            ctrl.send("ready")
            ch.send(2)
        })
    let msg = ctrl.recv()
    println("ready={} len={}", msg, ch.len())
    sleep_ms(20)
    ch.close()
    h.join()
    println("unreachable")
}
