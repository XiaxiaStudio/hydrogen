// 探针：常量数组每次取值应为独立副本（后续常量缓存实现不得共享可变数组）
const T = [1, 2]
const S = "hydro"

fn main() {
    var a = T
    var b = T
    a[0] = 9
    b.push(3)
    println("T={} {} a={} b={}", T.len(), T[0], a[0], b.len())
    println("S={} {} {}", S, S, S)
}
