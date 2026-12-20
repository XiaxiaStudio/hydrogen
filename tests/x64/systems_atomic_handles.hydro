// Atomic handles are shared heap cells: copying a handle shares the cell (no
// deep clone of the counter). Atomics work as struct fields, inside generic
// types/functions, in arrays/maps/boxes/options/mutex payloads, and in
// recursive types whose cycle is broken through a handle.
struct Shared { hits: AtomicUsize, label: String }

struct Node { id: Int, hits: AtomicUsize, next: Mutex<Option<Node>> }

struct Counter<T> { tag: T, value: AtomicUsize }

fn bump(a: AtomicUsize, n: Int) {
    for i in 0..n {
        a.fetch_add(1, Ordering::Relaxed);
    }
}

fn identity<T>(x: T) -> T { x }

fn main() {
    let a = AtomicUsize::new(0)
    let b = a
    bump(a, 3)
    bump(b, 4)
    println("copy {}", b.load(Ordering::SeqCst))

    // Handle in a struct: copying the struct copies the pointer.
    let s = Shared { hits: AtomicUsize::new(5), label: "s" }
    let s2 = s
    s2.hits.fetch_add(1, Ordering::Release)
    println("struct {} {}", s.hits.load(Ordering::Acquire), s2.label)

    // Generic struct + generic function instantiation with an atomic type arg.
    let c = Counter { tag: "c", value: AtomicUsize::new(10) }
    let c2 = c
    c2.value.fetch_add(2, Ordering::Relaxed)
    println("generic {} {}", c.value.load(Ordering::Relaxed), c2.tag)
    let id = identity(a)
    id.fetch_add(1, Ordering::AcqRel)
    println("identity {}", a.load(Ordering::SeqCst))

    // Array / Map / Box / Option hold handles that stay shared.
    let arr: Array<AtomicUsize> = [AtomicUsize::new(1), AtomicUsize::new(2)]
    let arr2 = arr
    arr[0].fetch_add(10, Ordering::Relaxed)
    println("array {} {}", arr2[0].load(Ordering::Relaxed), arr2[1].load(Ordering::Relaxed))

    let boxed: Box<AtomicU32> = Box::new(AtomicU32::new(9))
    let bx = boxed
    bx.get().store(11, Ordering::Relaxed)
    println("box {}", boxed.get().load(Ordering::Relaxed))

    let opt: Option<AtomicU32> = Option::Some(AtomicU32::new(20))
    match opt {
        Option::Some(x) => {
            x.fetch_add(2, Ordering::AcqRel);
            println("opt {}", x.load(Ordering::Relaxed))
        }
        Option::None => { println("none") }
    }

    let m: Map<String, AtomicU32> = Map { "k": AtomicU32::new(1) }
    m["k"].fetch_add(1, Ordering::Relaxed)
    println("map {}", m["k"].load(Ordering::Relaxed))

    // Closure capture shares the cell with the enclosing function.
    let h = spawn(|| {
            a.fetch_add(100, Ordering::SeqCst);
        })
    h.join()
    println("closure {}", a.load(Ordering::SeqCst))

    // Recursive type: the cycle goes through a handle (Mutex<Option<Node>>),
    // and the atomic field is still a shared cell across copies.
    let leaf = Node { id: 2, hits: AtomicUsize::new(0), next: Mutex::new(Option::None) }
    let root = Node { id: 1, hits: AtomicUsize::new(0), next: Mutex::new(Option::Some(leaf)) }
    let root2 = root
    root2.hits.fetch_add(5, Ordering::Relaxed)
    let child = root.next
    let g = child.lock()
    match g.get() {
        Option::Some(n) => {
            n.hits.fetch_add(7, Ordering::Relaxed);
            println("node {} {}", root.hits.load(Ordering::Relaxed), n.hits.load(Ordering::Relaxed))
        }
        Option::None => { println("none") }
    }
    g.unlock()
    println("root2 {}", root2.hits.load(Ordering::Relaxed))

    // Mutex payload holding an atomic handle keeps sharing it as well.
    let mtx = Mutex::new(AtomicU32::new(3))
    let got = mtx.with(|x| {
            x.fetch_add(1, Ordering::Relaxed);
            x
        })
    got.fetch_add(1, Ordering::Relaxed)
    let loaded = mtx.with(|x| x)
    println("mutex {}", loaded.load(Ordering::Relaxed))

    // Clone through an enum payload / struct pattern keeps sharing the cell.
    let o2: Option<AtomicU32> = Option::Some(AtomicU32::new(7))
    let o3 = o2
    match o3 {
        Option::Some(v) => { v.swap(8, Ordering::Release); }
        Option::None => {}
    }
    match o2 {
        Option::Some(v) => { println("option copy {}", v.load(Ordering::Acquire)) }
        Option::None => { println("option none") }
    }
}
