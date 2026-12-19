unsafe fn danger() -> Int {
    let x = 1
    let p: *const Int = addr_of(x)
    *p
}

fn main() {
    println("{}", danger())
}
