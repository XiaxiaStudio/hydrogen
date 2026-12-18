// 探针：常量惰性初始化：未使用不求值，首次使用后才初始化且只求值一次
fn noisy(tag: String, v: Int) -> Int {
    println("init {}", tag)
    v
}

const UNUSED: Int = noisy("unused", 1)
const LATE: Int = noisy("late", 40) + 2
const DEP: Int = LATE + 1

fn main() {
    let x = LATE
    println("x={}", x)
    let y = LATE
    println("y={}", y)
    let z = DEP
    println("z={}", z)
}
