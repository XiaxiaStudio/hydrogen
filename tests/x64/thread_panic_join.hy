// 探针：worker panic 在 join() 时于主线程重抛（先收到 worker 发送值，再 join；退出 101）
fn main() {
    let ch: Channel<Int> = channel()
    let h = spawn(|| {
            ch.send(41)
            panic("worker boom")
        })
    println("got={}", ch.recv())
    h.join()
}
