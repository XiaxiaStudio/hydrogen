// #[global_allocator]: a bounded, counting bump-pool allocator built only from
// raw_alloc + atomics (hook methods never allocate H values themselves). The
// runtime's heap growth - strings, arrays, closures, boxes, structs, maps and
// generic instantiations - is served by the alloc hook; array growth releases
// the old block through the dealloc hook (alloc-new + copy + dealloc-old).
// The hook prints two markers on stderr the first time each hook
// runs (plain String output allocates nothing).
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
            eprintln("pool hooks: alloc")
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
            eprintln("pool hooks: dealloc")
        }
    }
}

#[global_allocator]
fn make_pool() -> Pool {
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

struct Point {
    x: Int,
    y: Int,
}

struct Pair<T> {
    first: T,
    second: T,
}

fn make_pair<T>(a: T, b: T) -> Pair<T> {
    Pair { first: a, second: b }
}

fn swap_pair<T>(p: Pair<T>) -> Pair<T> {
    Pair { first: p.second, second: p.first }
}

fn main() {
    // Strings: concat allocates a new string on every `+` (through the hook).
    var text = "pool"
    for i in 0..10 {
        text = text + "-" + str(i)
    }
    println("text {}", text)

    // Arrays: push growth uses h_rt_realloc (alloc-new + copy + dealloc-old),
    // so the dealloc hook fires here.
    var nums: Array<Int> = []
    for i in 0..24 {
        nums.push(i * i)
    }
    println("nums len={} sum={}", nums.len(), nums.reduce(0, |acc, x| acc + x))

    // Closures and iterator nodes.
    let base = 100
    let add_base = |x: Int| x + base
    let doubled = [1, 2, 3].map(|x| add_base(x) * 2)
    println("closure {}", doubled)

    // Boxes and structs.
    var b = Box::new(Point { x: 3, y: 4 })
    b.set(Point { x: 5, y: 6 })
    println("box {} {}", b.get().x, b.get().y)

    // Generic structs/functions: monomorphized allocations also use the hook.
    let p = make_pair(7, 8)
    let q = swap_pair(p)
    println("pair {} {}", q.first, q.second)

    // Maps.
    var m: Map<String, Int> = Map { "a": 1, "b": 2 }
    m.insert("c", 3)
    println("map len={} a={} c={}", m.len(), m.get("a").unwrap(), m.get("c").unwrap())

    // The hooks may be called concurrently from worker threads; the pool's
    // state is atomic, so four workers can allocate at the same time. Each
    // worker appends to its own array and sends one sum back over a channel.
    let totals: Channel<Int> = channel()
    var handles: Array<JoinHandle> = []
    for t in 0..4 {
        let id = t
        let ch = totals
        handles.push(spawn(|| {
                var local: Array<Int> = []
                for i in 0..100 {
                    local.push(id * 100 + i)
                }
                ch.send(local.reduce(0, |acc, x| acc + x))
            }))
    }
    var thread_sum = 0
    for _ in 0..4 {
        thread_sum += totals.recv()
    }
    for h in handles {
        h.join()
    }
    println("threads {}", thread_sum)
}
