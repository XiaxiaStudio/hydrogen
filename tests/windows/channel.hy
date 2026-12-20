// Windows W2: Channel<T> semantics (FIFO, try, close, bounded capacity,
// Float bit patterns and aggregate elements cloned on send).
struct P { a: Int, b: String }

fn main() {
    let ch: Channel<Int> = channel()
    println("empty={} closed={}", ch.is_empty(), ch.is_closed())
    ch.send(1)
    ch.send(2)
    println("fifo={} {} none={}", ch.try_recv(), ch.try_recv(), ch.try_recv())
    ch.close()
    println("closed={} empty={} after={}", ch.is_closed(), ch.is_empty(), ch.try_recv())
    let b: Channel<Int> = channel(2)
    println("try={} {} {} len={}", b.try_send(10), b.try_send(11), b.try_send(12), b.len())
    println("recv={} len={}", b.recv(), b.len())
    let cf: Channel<Float> = channel()
    cf.send(1.5)
    cf.send(2.25)
    println("f={} {}", cf.recv(), cf.recv())
    let cp: Channel<P> = channel()
    cp.send(P { a: 7, b: "hi" })
    let q = cp.recv()
    println("p={} {}", q.a, q.b)
    let cb: Channel<Bool> = channel(1)
    println("bt={} {}", cb.try_send(true), cb.try_send(false))
    println("bv={}", cb.recv())
}
