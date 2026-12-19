// Regression: map over a diverging closure yields Array<Never>; the string
// helper for Never elements must not reference an empty assembler label.
fn main() {
    let a = [1, 2, 3]
    let b = a.map(|x| panic("boom"))
    println("unreachable {}", b)
}
