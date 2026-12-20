// 探针：Array 常用方法（pop/insert/remove/reverse/contains/first/last/slice/join/sort）
fn main() {
    var a = [3, 1, 2]
    println("contains={} first={} last={}", a.contains(2), a.first().unwrap_or(-1), a.last().unwrap_or(-1))
    println("pop={} len={}", a.pop().unwrap_or(-1), a.len())
    a.insert(1, 9)
    a.remove(0)
    a.reverse()
    println("after={}", a)
    let b = a.slice(0, 2)
    println("slice={} join={}", b, ["x", "y"].join("-"))
    a.clear()
    println("clear={}", a.is_empty())
    var f = [2.5, 0.5, 1.5]
    f.sort()
    println("fsort={}", f)
    var s = ["b", "a", "c"]
    s.sort()
    println("ssort={}", s)
}
