// Generic functions/structs over Mutex<T>/RwLock<T>, monomorphization of
// Mutex as a type argument (distinct payloads), and nested handle payloads.
struct Cell<T> {
    value: T,
    lock: Mutex<T>,
}

struct Pair<A, B> {
    first: A,
    second: B,
}

fn make<T>(v: T) -> Mutex<T> {
    Mutex::new(v)
}

fn id<T>(v: T) -> T {
    v
}

fn wrap<T>(v: T) -> Array<T> {
    var a: Array<T> = []
    a.push(v)
    a
}

fn with_lock<T>(m: Mutex<T>, f: fn (T) -> T) -> T {
    m.with(f)
}

fn change<T>(m: Mutex<T>, v: T) {
    var g = m.lock()
    g.set(v)
    g.unlock()
}

fn snapshot<T>(m: Mutex<T>) -> T {
    let g = m.lock()
    let v = g.get()
    g.unlock()
    v
}

fn rw_get<T>(rw: RwLock<T>) -> T {
    let r = rw.read()
    let v = r.get()
    r.unlock()
    v
}

fn rw_set<T>(rw: RwLock<T>, v: T) {
    var w = rw.write()
    w.set(v)
    w.unlock()
}

fn main() {
    let mi = make(10)
    let ms = make("str")
    let mf = make(1.25)
    let mid = id(mi)
    let msid = id(ms)
    let mfid = id(mf)
    println("ids={} {} {}", mid.with(|v| v), msid.with(|v| v), mfid.with(|v| v))
    println("wrapped={} {}", wrap(mi)[0].with(|v| v), wrap(ms)[0].with(|v| v))
    println("generic={} {}", with_lock(mi, |v| v + 1), with_lock(mi, |v| v * 2))
    change(mi, 5)
    println("after_change={}", snapshot(mi))
    change(ms, "changed")
    println("string={}", snapshot(ms))
    let mf2 = make(2.5)
    let _r = with_lock(mf2, |v| v + 0.5)
    println("float={}", snapshot(mf2))

    let cell: Cell<String> = Cell { value: "label", lock: make("payload") }
    let cell2 = cell
    change(cell2.lock, "new")
    println("cell={} {}", cell.value, snapshot(cell.lock))

    // Nested Mutex: the outer payload is an inner Mutex handle; copying the
    // payload copies the handle and shares the inner cell.
    let inner = Mutex::new(1)
    let outer = Mutex::new(inner)
    let got_inner = outer.with(|ii| ii)
    let _r2 = got_inner.with(|v| v + 10)
    let _r3 = outer.with(|ii| ii).with(|v| v + 100)
    println("nested={} mid={}", inner.with(|v| v), _r2)

    let a1 = make(1)
    let a2 = make(2)
    let arr: Array<Mutex<Int>> = [a1, a2]
    let arr2 = arr
    let _r4 = arr2[0].with(|v| v + 10)
    println("array={} {}", arr[0].with(|v| v), arr[1].with(|v| v))

    let pair = Pair { first: make(3), second: make("s") }
    let pair2 = pair
    let _r5 = pair2.first.with(|v| v + 1)
    change(pair2.second, "t")
    println("pair={} {}", snapshot(pair.first), snapshot(pair.second))

    let rw = RwLock::new(7)
    println("rw={}", rw_get(rw))
    rw_set(rw, rw_get(rw) + 1)
    println("rw_set={}", rw_get(rw))
    let rws: RwLock<String> = RwLock::new("x")
    rw_set(rws, "y")
    println("rw_string={}", rw_get(rws))
}
