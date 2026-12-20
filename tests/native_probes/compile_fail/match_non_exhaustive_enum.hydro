// 编译失败探针：枚举 match 缺少分支（sema 必须报穷尽性错误）
enum Color { Red, Green, Blue }

fn main() {
    let c = Color::Red
    match c {
        Color::Red => println("red"),
        Color::Green => println("green"),
    }
}
