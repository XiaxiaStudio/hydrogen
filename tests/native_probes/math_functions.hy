// 探针：sin/cos/tan/log/exp/pow 等浮点数学函数
fn main() {
    println("{}", sin(0.0) == 0.0)
    println("{}", cos(0.0) == 1.0)
    println("{}", tan(0.0) == 0.0)
    println("{}", log(1.0) == 0.0)
    println("{}", exp(0.0) == 1.0)
    println("{}", pow(2.0, 10.0) == 1024.0)
    println("{}", 4.0.pow(0.5) == 2.0)
    println("{}", 16.0.sqrt() == 4.0)
}
