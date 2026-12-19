// Map<Int,Int> insert + lookup: exposes the linear-scan Map runtime.
fn main() {
    var m: Map<Int, Int> = Map {}
    var i = 0
    while i < 4000 {
        m[i] = i * 2
        i += 1
    }
    var s = 0
    i = 0
    while i < 4000 {
        s += m[i]
        i += 1
    }
    println("{}", s)
}
