// 探针：向已关闭 Channel 发送应 panic（错误信息与退出码 101 对齐参考）
fn main() {
    let ch: Channel<Int> = channel()
    ch.close()
    println("closed={}", ch.is_closed())
    ch.send(1)
}
