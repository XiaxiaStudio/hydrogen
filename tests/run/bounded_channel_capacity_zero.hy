fn main() {
    let n = 0
    let ch: Channel<Int> = channel(n)
    println("created len={}", ch.len())
}
