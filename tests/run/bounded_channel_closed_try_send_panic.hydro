fn main() {
    let ch: Channel<Int> = channel(2)
    ch.close()
    println("closed={}", ch.is_closed())
    let ok = ch.try_send(7)
    println("ok={}", ok)
}
