// 探针：Float 打印/格式化/str 应与 C++ 参考（setprecision(15)）一致
fn main() {
    println("{}", 0.0)
    println("{}", 1.5)
    println("{}",-2.25)
    println("{}", PI)
    println("{}", 2.0 * PI)
    println("{}", 1.0 / 3.0)
    println("{}", 0.1 + 0.2)
    println("{}", 1e15)
    println("{}", 1e16)
    println("{}", 1e-5)
    println("{}", 1.5e-4)
    println("{}", 123456789012345.0)
    println("{}", 1.0 / 0.0)
    println("{}", 0.0 / 0.0)
    println("fmt={} str={}", format("x={}", 3.25), str(3.25))
    println("single={}", 2.5)
}
