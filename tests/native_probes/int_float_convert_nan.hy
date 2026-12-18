// 探针：int(Float) 非有限值应 panic（参考：cannot convert non-finite Float to Int）
fn main() {
    let z = 0.0
    println("nan={}", int(z / z))
}
