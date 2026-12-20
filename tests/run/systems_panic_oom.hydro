// A #[global_allocator] that runs out of pool memory: h_rt_alloc gets null
// from the alloc hook, panics "out of memory", and the #[panic_handler]
// receives that runtime panic (default "panic: out of memory" + 101 is
// suppressed). Also proves runtime heap growth goes through the hook: without
// the hook the default bump allocator would never fail here.
struct Tiny {
    base: *mut Bool,
    cap: Int,
    used: AtomicUsize,
}

impl Allocator for Tiny {
    fn alloc(self, size: Int) -> *mut Bool {
        let cur = self.used.fetch_add(size, Ordering::Relaxed)
        if cur + size > self.cap {
            return 0 as *mut Bool
        }
        unsafe { self.base.byte_add(cur) }
    }

    fn dealloc(self, ptr: *mut Bool, size: Int) {
    }
}

#[global_allocator]
fn make_tiny() -> Tiny {
    unsafe { Tiny { base: raw_alloc(512), cap: 512, used: AtomicUsize::new(0) } }
}

#[panic_handler]
fn on_panic(msg: String) -> Never {
    eprintln("panic handler: {}", msg)
    exit(17)
}

fn main() {
    println("start")
    var s = "abcdefgh"
    for _ in 0..20 {
        s = s + s
    }
    println("unreachable {}", s.len())
}
