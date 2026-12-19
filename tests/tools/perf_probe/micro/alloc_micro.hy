// 300k small Array<Int> allocations (array literal + push + drop).
fn main() {
    var i = 0
    var total = 0
    while i < 300000 {
        var a: Array<Int> = [i]
        total += a[0]
        i += 1
    }
    println("{}", total)
}
