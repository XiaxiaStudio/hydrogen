// Raw pointers: addr_of/addr_of_mut, deref, casts, null, unsafe blocks/fn.
unsafe fn read(p: *const Int) -> Int {
    *p
}

unsafe fn add_to(p: *mut Int, delta: Int) {
    let old = *p
    *p = old + delta
}

fn main() {
    var count = 3
    var other = 9
    unsafe {
        let p: *mut Int = addr_of_mut(count)
        let q: *const Int = addr_of(count)
        println("init {} {}", *p, *q)
        *p = 10
        add_to(p, 5)
        println("updated {} {}", count, read(q))
        let n = p as Int
        let round = n as *mut Int
        println("roundtrip {} {}", round == p, *round)
        let c: *const Int = p
        println("coerce {} {}", c == q, *c)
    }
    let zero: *const Int = 0 as *const Int
    let one: *const Int = 1 as *const Int
    println("null {} {} {}", zero.is_null(), one.is_null(), zero == one)
    var x = 7
    let px: *const Int = addr_of(x)
    let py: *const Int = addr_of(other)
    println("equality {} {} {}", px == addr_of(x), px != py, px == py)
    unsafe {
        println("values {} {}", *px, *py)
    }
}
