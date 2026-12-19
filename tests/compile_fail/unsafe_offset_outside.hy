fn main() {
    var x = 1
    let p: *mut Int = addr_of_mut(x)
    let q = p.add(1)
    println("{}", q.is_null())
}
