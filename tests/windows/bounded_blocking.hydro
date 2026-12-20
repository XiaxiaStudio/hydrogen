// Windows W2: bounded Channel blocking send/recv wakeups across threads.
fn main() {
    let ch: Channel<Int> = channel(1)
    let ctrl: Channel<String> = channel()
    let h = spawn(|| {
            ch.send(1)
            ctrl.send("armed")
            ch.send(2)
            ch.send(3)
            ctrl.send("sent")
        })
    let msg = ctrl.recv()
    let full_try = ch.try_send(99)
    println("armed={} len={} full_try={}", msg, ch.len(), full_try)
    println("first={}", ch.recv())
    println("second={}", ch.recv())
    println("third={}", ch.recv())
    println("sent={}", ctrl.recv())
    h.join()
    println("len={} empty={}", ch.len(), ch.is_empty())
}
