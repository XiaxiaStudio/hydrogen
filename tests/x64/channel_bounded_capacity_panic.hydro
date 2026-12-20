// 探针：有界 Channel 非法容量（<=0）panic，错误文本与退出码 101 对齐参考
fn main() {
    let n = 0
    let ch: Channel<Int> = channel(n)
    println("unreachable len={}", ch.len())
}
