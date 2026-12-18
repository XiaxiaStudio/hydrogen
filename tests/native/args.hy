fn main() {
    let a = args()
    println("len={}", a.len())
    for i in 1..a.len() {
        println("arg{}={}", i, a[i])
    }
}
