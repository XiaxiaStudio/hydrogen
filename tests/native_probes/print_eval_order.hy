// 探针：println/print 的格式字面量与参数副作用求值顺序
fn noisy(tag: String, v: Int) -> Int {
    println("eval {}", tag)
    v
}

fn main() {
    println("ret={}", noisy("a", 7))
    print("pre=")
    println("{}", noisy("b", 8))
    println("two={} {}", noisy("c", 9), noisy("d", 10))
    let s = format("f={}", noisy("e", 11))
    println("s={}", s)
}
