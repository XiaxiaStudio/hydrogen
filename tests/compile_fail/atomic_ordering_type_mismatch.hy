// Ordering arguments must have type Ordering (Int is not implicitly converted).
fn main() {
    let a = AtomicU32::new(1)
    println("{}", a.load(1))
}
