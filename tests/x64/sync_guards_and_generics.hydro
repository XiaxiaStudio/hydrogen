trait Show {
    fn show(self) -> String
}

struct Pair {
    a: Int,
    b: Int,
}

struct Holder {
    lock: Mutex<Int>,
}

struct Cell<T> {
    value: T,
    lock: Mutex<T>,
}

struct Entry {
    label: String,
    count: Mutex<Int>,
}

impl Show for Entry {
    fn show(self) -> String {
        self.label + ":" + self.count.with(|v| v).to_string()
    }
}

fn nothing() {}

fn make<T>(v: T) -> Mutex<T> {
    Mutex::new(v)
}

fn with_lock<T>(m: Mutex<T>, f: fn (T) -> T) -> T {
    m.with(f)
}

fn change<T>(m: Mutex<T>, v: T) {
    var g = m.lock()
    g.set(v)
    g.unlock()
}

fn main() {
    // Guard handles are copies of the guard: the lock is owned once.
    let m = Mutex::new(Pair { a: 1, b: 2 })
    let alias = m
    var g = m.lock()
    let gcopy = g
    var p = gcopy.get()
    p.a = 10
    g.set(p)
    println("guard_copy={}", gcopy.get())
    gcopy.unlock()
    let ag = alias.lock()
    println("alias={}", ag.get())
    ag.unlock()

    // `with` hands the closure a clone and stores its result.
    let ma = Mutex::new( [1, 2])
    let returned = ma.with(|a| {
            var b = a
            b.push(3)
            b
        })
    println("with_array={} returned={}", ma.with(|a| a), returned)

    // Box / struct / array / Map copies share the handle, never the payload.
    let mi = Mutex::new(5)
    let boxed = Box::new(mi)
    let boxed2 = boxed
    let _r1 = boxed2.get().with(|v| v + 1)
    println("boxed={} mi={}", mi.with(|v| v), boxed.get().with(|v| v))

    let h = Holder { lock: make(7) }
    let h2 = h
    let _r2 = h2.lock.with(|v| v + 1)
    println("holder={}", h.lock.with(|v| v))

    let arr: Array<Mutex<Int>> = [make(1), make(2)]
    let arr2 = arr
    let _r3 = arr2[0].with(|v| v + 10)
    println("array={} {}", arr[0].with(|v| v), arr[1].with(|v| v))

    var mm: Map<String, Mutex<Int>> = Map {}
    mm.insert("k", make(3))
    let mm2 = mm
    let _r4 = mm2.get("k").unwrap().with(|v| v + 4)
    println("map={}", mm.get("k").unwrap().with(|v| v))

    // Generic functions and generic structs over Mutex<T>.
    let gi = make(10)
    let a = with_lock(gi, |v| v + 1)
    let b = with_lock(gi, |v| v * 2)
    change(gi, 5)
    println("generic={} {} {}", gi.with(|v| v), a, b)

    let mc: Cell<String> = Cell { value: "x", lock: make("y") }
    let mc2 = mc
    change(mc2.lock, "z")
    println("cell={} {}", mc.value, mc.lock.with(|v| v))

    let mf = make(1.25)
    let _r5 = with_lock(mf, |v| v + 0.5)
    println("generic_float={}", mf.with(|v| v))

    let mu = Mutex::new(nothing())
    var gu = mu.lock()
    let _u = gu.get()
    gu.set(nothing())
    gu.unlock()
    let _u2 = mu.with(|u| nothing())
    println("unit={}", mu.with(|u| { nothing() }))

    // Trait-object payload holding a Mutex handle: cloning the trait object
    // shares the handle; a payload with a Mutex field is not printable.
    let entry = Entry { label: "e", count: Mutex::new(1) }
    let d: dyn Show = entry
    println("dyn={}", d.show())
    let d2 = d
    let _r6 = entry.count.with(|v| v + 1)
    println("dyn_after={} {}", d2.show(), entry.count.with(|v| v))
    println("dyn_fmt={}", d2)

    // A closure value capturing a handle can be spawned on several threads.
    let shared = Mutex::new(0)
    let worker: fn () -> Unit = || {
        let _r7 = shared.with(|v| v + 1)
    }
    var hs: Array<JoinHandle> = []
    for i in 0..4 {
        hs.push(spawn(worker))
    }
    for h in hs { h.join() }
    println("workers={}", shared.with(|v| v))
}
