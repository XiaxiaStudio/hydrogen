// 探针：Channel 基本语义（FIFO/try_recv Option/close/排空/多类型，单线程确定性）
fn main() {
    let ch: Channel<Int> = channel()
    println("empty={} closed={}", ch.is_empty(), ch.is_closed())
    ch.send(1)
    ch.send(2)
    ch.send(3)
    println("empty2={} fifo={} {} {}", ch.is_empty(), ch.try_recv(), ch.try_recv(), ch.try_recv())
    println("none={}", ch.try_recv())
    ch.close()
    println("closed={} empty={}", ch.is_closed(), ch.is_empty())
    println("after={} {}", ch.try_recv(), ch.try_recv())
    let ch2: Channel<String> = channel()
    ch2.send("x")
    ch2.send("y")
    ch2.close()
    println("drain={} {} {}", ch2.try_recv(), ch2.try_recv(), ch2.try_recv())
}
