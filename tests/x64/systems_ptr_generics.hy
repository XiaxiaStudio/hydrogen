// Raw pointers in generics, struct fields, closures, arrays and Option/match.
struct Node { value: Int, next: *const Node }
struct Cell<T> { ptr: *mut T }

fn read_at<T>(p: *const T, offset: Int) -> T {
    unsafe {*(p.add(offset)) }
}

fn write_at<T>(p: *mut T, offset: Int, value: T) {
    unsafe { p.add(offset).write(value) }
}

fn null_ptr<T>() -> *const T {
    0 as *const T
}

fn main() {
    var xs = [1, 2, 3, 4]
    unsafe {
        let base: *mut Int = addr_of_mut(xs[0])
        write_at(base, 2, 30)
        println("read {} {} {}", read_at(base, 0), read_at(base, 2), read_at(base, 3))
    }

    var a = Node { value: 1, next: 0 as *const Node }
    var b = Node { value: 2, next: 0 as *const Node }
    a.next = addr_of(b)
    unsafe {
        let cur: *const Node = addr_of(a)
        println("nodes {} {}", (*cur).value, (*(*cur).next).value)
    }
    let none: *const Node = null_ptr()
    println("null {}", none.is_null())

    let cell = Cell { ptr: addr_of_mut(a.value) }
    unsafe {
        *cell.ptr = 11
    }
    println("cell {}", a.value)

    let px: *const Int = addr_of(a.value)
    let read_closure = || unsafe {*px }
    println("closure {}", read_closure())

    let opt: Option<*mut Int> = Option::Some(addr_of_mut(a.value))
    match opt {
        Option::Some(p) => unsafe { p.write(12) },
        Option::None => {},
    }
    println("opt {}", a.value)
}
