fn main() {
    let ch: Channel<Int> = channel(2)
    ch.send(1)
    ch.close()
    println("drain={}", ch.recv())
    println("empty={} closed={}", ch.is_empty(), ch.is_closed())
    let x = ch.recv()
    println("x={}", x)
}
