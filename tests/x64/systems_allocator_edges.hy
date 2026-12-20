// #[global_allocator] edge cases: allocations made while the factory runs
// use the bootstrap bump allocator, after the factory returns every heap
// allocation (strings, arrays, maps, sets) and growth release routes through
// the user hooks.
struct Pool {
    base: *mut Bool,
    cap: Int,
    used: AtomicUsize,
    allocs: AtomicUsize,
    frees: AtomicUsize,
}

impl Allocator for Pool {
    fn alloc(self, size: Int) -> *mut Bool {
        let n = self.allocs.fetch_add(1, Ordering::Relaxed)
        if n == 0 {
            eprintln("hooks alloc")
        }
        let cur = self.used.fetch_add(size, Ordering::Relaxed)
        if cur + size > self.cap {
            return 0 as *mut Bool
        }
        unsafe { self.base.byte_add(cur) }
    }

    fn dealloc(self, ptr: *mut Bool, size: Int) {
        let f = self.frees.fetch_add(1, Ordering::Relaxed)
        if f == 0 {
            eprintln("hooks dealloc")
        }
    }
}

#[global_allocator]
fn make_pool() -> Pool {
    // format()/eprintln() allocate H values while h_alloc_ready is still 0,
    // so they exercise the bootstrap bump allocator before the hooks go live.
    let label = format("boot-{}", 42)
    eprintln("factory {}", label)
    unsafe {
        Pool {
            base: raw_alloc(1048576),
            cap: 1048576,
            used: AtomicUsize::new(0),
            allocs: AtomicUsize::new(0),
            frees: AtomicUsize::new(0),
        }
    }
}

fn main() {
    var text = "a"
    for i in 0..12 {
        text = text + str(i)
    }
    println("text {} {}", text, text.len())

    var nums: Array<Int> = []
    for i in 0..40 {
        nums.push(i * i)
    }
    println("nums {} {}", nums.len(), nums.reduce(0, |acc, x| acc + x))

    var s: Set<Int> = Set {}
    for i in 0..40 {
        let ok = s.insert(i * 2);
    }
    println("set {} {}", s.len(), s.contains(10))

    var m: Map<Int, Int> = Map {}
    for i in 0..40 {
        m.insert(i, i + 1)
    }
    println("map {} {}", m.len(), m[20])

    let copy = text
    text = text + "!"
    println("copy {} {}", copy, text)
}
