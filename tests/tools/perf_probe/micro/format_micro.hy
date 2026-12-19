// 200k single-Int format() calls (string conversion + concat).
fn main() {
    var i = 0
    var total = 0
    while i < 200000 {
        let s = format("{}", i)
        total += len(s)
        i += 1
    }
    println("{}", total)
}
