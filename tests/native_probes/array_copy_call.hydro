// 探针：函数传参与返回的数组复制语义
fn id(x: Array<Int>) -> Array<Int> { x }

fn touch(x: Array<Int>) -> Int {
    var y = x
    y[0] = 99
    x[0]
}

fn make() -> Array<Int> {
    var r = [7, 8]
    r.push(9)
    r
}

fn main() {
    var a = [1, 2]
    var b = id(a)
    b[0] = 5
    println("ret a0={} b0={}", a[0], b[0])
    var c = [1, 2]
    let x0 = touch(c)
    println("param x0={} c0={}", x0, c[0])
    var m = make()
    m[0] = 70
    println("make m={} {}", m.len(), m[0])
}
