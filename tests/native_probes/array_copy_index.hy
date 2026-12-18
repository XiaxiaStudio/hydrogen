// 探针：数组赋值后的值语义独立性（索引写入不得影响原数组）
fn main() {
    let a = [1, 2]
    let b = a
    var c = b
    c[0] = 9
    println("let a0={} b0={} c0={}", a[0], b[0], c[0])
    var d = [1, 2]
    var e = d
    e[0] = 7
    println("var d0={} e0={}", d[0], e[0])
}
