// 探针：闭式求和循环优化（小规模输入与 C++ 参考逐字节一致；含负界、回绕初值、多局部栈槽）
fn sum_le(n: Int) -> Int {
    var i = 1
    var s = 0
    while i <= n {
        s += i
        i += 1
    }
    s
}
fn sum_lt(n: Int) -> Int {
    var i = 1
    var s = 0
    while i < n {
        s = s + i
        i = i + 1
    }
    s
}
fn sum_wrap(n: Int, start: Int, init: Int) -> Int {
    var i = start
    var s = init
    while i <= n {
        s += i
        i += 1
    }
    s
}
fn sum_many_locals(n: Int) -> Int {
    let a0 = 0
    let a1 = 1
    let a2 = 2
    let a3 = 3
    let a4 = 4
    let a5 = 5
    let a6 = 6
    let a7 = 7
    let a8 = 8
    let a9 = 9
    var i = 2
    var s = 100
    while i <= n {
        s += i
        i += 1
    }
    s + a0 + a1 + a2 + a3 + a4 + a5 + a6 + a7 + a8 + a9
}
fn main() {
    for n in [-5, 0, 1, 2, 10, 1000] {
        println("{}: {} {} {}", n, sum_le(n), sum_lt(n), sum_many_locals(n))
    }
    println("wrap={}", sum_wrap(10, 3, 9223372036854775804))
    println("neg={}", sum_wrap(4,-3, 7))
}
