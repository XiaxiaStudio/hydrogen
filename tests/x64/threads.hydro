fn main() {
    let ch: Channel<Int> = channel()
    var handles: Array<JoinHandle> = []
    for p in 0..4 {
        let id = p
        handles.push(spawn(|| {
                for j in 0..100 {
                    ch.send(id * 1000 + j)
                }
            }))
    }
    var sum = 0
    for i in 0..400 {
        sum += ch.recv()
    }
    for h in handles { h.join() }
    println("sum={}", sum)

    let c2: Channel<String> = channel()
    let h2 = spawn(|| {
            c2.send("a")
            c2.send("b")
            c2.close()
        })
    let a = c2.recv()
    let b = c2.recv()
    h2.join()
    println("{} {} closed={} empty={}", a, b, c2.is_closed(), c2.is_empty())
    println("try={}", c2.try_recv())

    let c3: Channel<Int> = channel()
    c3.send(7)
    println("try2={} then={}", c3.try_recv(), c3.try_recv())
}
