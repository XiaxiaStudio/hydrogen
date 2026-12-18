// 编译失败探针：for 迭代期间修改被迭代的根变量（sema 必须拒绝，两个后端诊断一致）
fn main() {
    var a = [1, 2]
    for x in a {
        a.push(x)
    }
    println("{}", a.len())
}
