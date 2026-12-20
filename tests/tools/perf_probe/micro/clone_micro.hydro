// Value-semantics deep copy of a 100k Int array, 200 times.
fn main() {
    var a: Array<Int> = filled_array(1, 100000)
    var i = 0
    var total = 0
    while i < 200 {
        let b = a
        total += b[0]
        i += 1
    }
    println("{}", total)
}
