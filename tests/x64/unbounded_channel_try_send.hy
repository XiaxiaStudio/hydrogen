fn main() {
    let ch: Channel<Int> = channel()
    println("len0={} empty={}", ch.len(), ch.is_empty())
    let a = ch.try_send(5)
    let b = ch.try_send(6)
    ch.send(7)
    println("try={} {} len={}", a, b, ch.len())
    println("recv={} {} {}", ch.recv(), ch.recv(), ch.recv())
    println("len0b={} empty={}", ch.len(), ch.is_empty())
    let ch2: Channel<String> = channel()
    ch2.close()
    println("closed={} after={}", ch2.is_closed(), ch2.try_recv())
}
