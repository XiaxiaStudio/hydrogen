// 5000 growing String concatenations: String + String is O(n) copy.
fn main() {
    var s = ""
    var i = 0
    while i < 5000 {
        s = s + "x"
        i += 1
    }
    println("{}", len(s))
}
