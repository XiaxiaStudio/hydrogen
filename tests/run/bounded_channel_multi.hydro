fn main() {
    let ch: Channel<Int> = channel(2)
    let results: Channel<Int> = channel()
    var producers: Array<JoinHandle> = []
    for p in 0..4 {
        let id = p
        producers.push(spawn(|| {
                for j in 0..50 {
                    ch.send(id * 100 + j)
                }
            }))
    }
    var consumers: Array<JoinHandle> = []
    for c in 0..2 {
        consumers.push(spawn(|| {
                var s = 0
                for i in 0..100 {
                    s += ch.recv()
                }
                results.send(s)
            }))
    }
    for h in producers { h.join() }
    for h in consumers { h.join() }
    let total = results.recv() + results.recv()
    println("total={}", total)
    println("empty={} len={}", ch.is_empty(), ch.len())
}
