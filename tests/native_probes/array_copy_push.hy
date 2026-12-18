// 探针：数组复制后 push 的值语义独立性（含容量增长后的原地追加）
fn main() {
    let a = [1]
    let b = a
    var c = b
    c.push(2)
    println("let a={} b={} c={}", a.len(), b.len(), c.len())
    var d = [1, 2]
    d.push(3)
    var e = d
    e.push(4)
    println("grow d={} e={}", d.len(), e.len())
    d[1] = 99
    println("d1={} e1={}", d[1], e[1])
}
