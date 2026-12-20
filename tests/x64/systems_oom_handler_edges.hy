// Out-of-memory raised by a #[global_allocator] hook routes through
// #[panic_handler] with the message "out of memory" and the handler's own
// output/exit status (not the default stderr + exit 101 path).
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
    unsafe { Tiny { base: raw_alloc(384), cap: 384, used: AtomicUsize::new(0) } }
}

#[panic_handler]
fn on_panic(msg: String) -> Never {
    println("oom routed: {}", msg)
    exit(19)
}

fn main() {
    println("start")
    var s = "abcdefgh"
    for _ in 0..20 {
        s = s + s
    }
    println("unreachable {}", s.len())
}
