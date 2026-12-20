// 探针：spawn/JoinHandle 共享 Channel（多 worker 聚合排序、闭包按值捕获、worker 关闭 channel）
fn worker(id: Int, ch: Channel<Int>) {
    ch.send(id * 10 + 1)
    ch.send(id * 10 + 2)
}

fn main() {
    let ch: Channel<Int> = channel()
    var hs: Array<JoinHandle> = []
    for id in 0..4 {
        let cid = id
        hs.push(spawn(|| worker(cid, ch)))
    }
    var vals: Array<Int> = []
    for i in 0..8 {
        vals.push(ch.recv())
    }
    for h in hs {
        h.join()
    }
    vals.sort()
    println("vals={}", vals)
    var k = 7
    let ch2: Channel<Int> = channel()
    let h2 = spawn(|| {
            ch2.send(k + 1)
            ch2.send(k + 2)
        })
    k = 99
    println("captured={} {}", ch2.recv(), ch2.recv())
    h2.join()
    let ch3: Channel<Int> = channel()
    let h3 = spawn(|| {
            ch3.send(42)
            ch3.close()
        })
    // Join before observing close(): the worker closes the channel after its
    // send, so checking is_closed() first raced with the worker (flaky under
    // load, e.g. sanitizer runs). The output is unchanged.
    let v3 = ch3.recv()
    h3.join()
    println("closed_recv={} closed={}", v3, ch3.is_closed())
}
