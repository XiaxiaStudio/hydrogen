// 编译失败探针：常量直接循环依赖（sema 必须报错）
const A: Int = B + 1
const B: Int = A + 1

fn main() {
    println("{}", A)
}
