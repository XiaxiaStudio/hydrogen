// 探针：闭包按值捕获（外部变量之后修改不影响闭包；数组/结构体捕获独立；每次调用局部状态独立）
struct Snapshot {
    x: Int,
    arr: Array<Int>,
}

fn main() {
    var x = 10
    var arr = [1, 2]
    let read_x = || x
    let read_len = || arr.len()
    let read_first = || arr[0]
    x = 99
    arr.push(3)
    arr[0] = 9
    println("x={} arr={} closure_len={} closure_first={}", x, arr.len(), read_len(), read_first())
    println("read_x={}", read_x())
    var s = Snapshot { x: 1, arr: [10, 20] }
    let read_sx = || s.x
    let read_sarr_len = || s.arr.len()
    let read_sarr0 = || s.arr[0]
    s.x = 7
    s.arr.push(30)
    s.arr[0] = 99
    println("s=({},{},{}) clo_x={} clo_len={} clo_0={}", s.x, s.arr.len(), s.arr[0], read_sx(), read_sarr_len(), read_sarr0())
    let make = |n: Int| {
        let k = n
            |v: Int| v + k
    }
    let add5 = make(5)
    println("add5={}", add5(7))
    let counter = || {
        var c = 0
        c += 1
        c
    }
    println("counter={} {}", counter(), counter())
}
