// 探针：for 迭代字符串（按 UTF-8 字节给出单字节 String）
fn main() {
    var out = ""
    for c in "abc" {
        out = out + c + "."
    }
    println("{}", out)
}
