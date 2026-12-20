// Structural equality for arrays (previously an unsupported construct; now
// arrays compare element-by-element, including nested arrays and Float NaN
// semantics).
fn main() {
    let a = [1, 2]
    let b = [1, 2]
    let c = [1, 3]
    println("{} {} {} {}", a == b, a != b, a == c, a != c)
    let e1: Array<Int> = []
    let e2: Array<Int> = []
    println("{} {}", a == [1, 2, 3], e1 == e2)
    let s1 = ["a", "b"]
    let s2 = ["a", "b"]
    let s3 = ["a", "c"]
    println("{} {} {}", s1 == s2, s1 == s3, s1 != s3)
    let f1 = [1.5, 2.5]
    let f2 = [1.5, 2.5]
    println("{} {}", f1 == f2, f1 != f2)
    let nan = 0.0 / 0.0
    let fn1 = [nan]
    let fn2 = [nan]
    println("{} {} {}", fn1 == fn2, fn1 != fn2, nan == nan)
    let n1 = [ [1, 2], [3]]
    let n2 = [ [1, 2], [3]]
    let n3 = [ [1, 2], [4]]
    println("{} {} {}", n1 == n2, n1 == n3, n1 != n3)
}
