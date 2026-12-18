// 探针：数组高阶方法（map/filter/reduce/any/all/find）
fn main() {
    let a = [1, 2, 3, 4]
    println("map={}", a.map(|x| x * 2))
    println("filter={}", a.filter(|x| x > 2))
    println("reduce={}", a.reduce(0, |acc, x| acc + x))
    println("any={} all={} find={}", a.any(|x| x == 3), a.all(|x| x > 0), a.find(|x| x > 3).unwrap_or(-1))
}
