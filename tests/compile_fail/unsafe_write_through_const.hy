fn main() {
    var x = 1
    let p: *const Int = addr_of(x)
    unsafe {
        *p = 2
    }
}
