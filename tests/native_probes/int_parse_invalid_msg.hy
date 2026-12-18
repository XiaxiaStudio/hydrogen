// 探针：int(String) 非法输入的 panic 信息与输出时机
fn main() {
    println("bad={}", int("abc"))
}
