// 编译失败探针：Int match 缺少通配分支（sema 必须报穷尽性错误）
fn main() {
    let x = 2
    match x {
        0 => println("zero"),
        1 => println("one"),
    }
}
