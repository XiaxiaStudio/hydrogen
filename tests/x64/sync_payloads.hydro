// Mutex/RwLock payload value semantics: Float bit patterns (including NaN),
// String, struct, array, map, enum, Bool and Unit payloads; get/set/with and
// RwLock guard get/set; guard copies share the lock without re-locking.
struct Point {
    x: Int,
    y: Int,
}

enum Tag {
    A(Int),
    B(String),
}

fn nothing() {}

fn main() {
    // Float payload: bit patterns survive get/set/with; NaN stays NaN.
    let mf: Mutex<Float> = Mutex::new(1.5)
    println("f_with={}", mf.with(|v| v * 2.0))
    var gf = mf.lock()
    let fv = gf.get()
    gf.set(fv + 0.25)
    gf.unlock()
    let g1 = mf.lock()
    let fget = g1.get()
    g1.unlock()
    println("f_now={} f_get={}", mf.with(|v| v), fget)
    let nan = 0.0 / 0.0
    let mn = Mutex::new(nan)
    let nv = mn.with(|v| v)
    println("nan_not_self={} nan_fmt={}", nv != nv, nv)

    // String payload.
    let ms: Mutex<String> = Mutex::new("alpha")
    let s1 = ms.with(|s| s + "-beta")
    var gs = ms.lock()
    let cur = gs.get()
    gs.set(cur + "-gamma")
    gs.unlock()
    let gs2 = ms.lock()
    let sfin = gs2.get()
    gs2.unlock()
    println("s={} s1={} sfin={}", ms.with(|s| s), s1, sfin)

    // Struct payload: get returns a deep clone, set stores an owned copy.
    let mp = Mutex::new(Point { x: 1, y: 2 })
    var gp = mp.lock()
    var p = gp.get()
    p.x = 10
    let p_before = gp.get()
    gp.set(p)
    gp.unlock()
    let p_after = mp.with(|q| q)
    let p_with = mp.with(|q| Point { x: q.x + q.y, y: q.x - q.y })
    println("p_before={} after={} with={}", p_before, p_after, p_with)

    // Array payload.
    let ma = Mutex::new( [1, 2, 3])
    let ret = ma.with(|a| {
            var b = a
            b.push(4)
            b
        })
    let a_seen = ma.with(|a| a)
    println("arr={} ret={}", a_seen, ret)

    // Map payload.
    var base: Map<String, Int> = Map {}
    base.insert("a", 1)
    let mm = Mutex::new(base)
    let ins = mm.with(|m| {
            var c = m
            c.insert("b", 2)
            c
        })
    let gmap = mm.lock()
    let mapv = gmap.get()
    gmap.unlock()
    println("map_len={} ins_len={}", mapv.len(), ins.len())

    // Enum payload.
    let me = Mutex::new(Tag::A(5))
    let e1 = me.with(|t| t)
    var ge = me.lock()
    ge.set(Tag::B("beta"))
    ge.unlock()
    let e2 = me.with(|t| t)
    println("enum={} enum2={}", e1, e2)

    // Expected-type-driven payload inference (Option payload).
    let mo: Mutex<Option<Int>> = Mutex::new(Option::None)
    let ov = mo.with(|o| o)
    println("opt_none={}", match ov { Option::Some(_) => 1, Option::None => 0 })
    let mo2: Mutex<Option<Int>> = Mutex::new(Option::Some(4))
    let ov2 = mo2.with(|o| o)
    println("opt_some={}", match ov2 { Option::Some(v) => v, Option::None => -1 })

    // Bool and Unit payloads.
    let mb = Mutex::new(true)
    let bv = mb.with(|b| !b)
    println("bool={} now={}", bv, mb.with(|b| b))
    let mu = Mutex::new(nothing())
    let _u = mu.with(|u| nothing())
    var gu = mu.lock()
    let _ug = gu.get()
    gu.set(nothing())
    gu.unlock()
    println("unit={}", mu.with(|u| nothing()))

    // RwLock payloads (Float, String, struct).
    let rwf = RwLock::new(2.5)
    let rwf_r = rwf.read()
    let rwf_val = rwf_r.get()
    rwf_r.unlock()
    var rwf_w = rwf.write()
    rwf_w.set(rwf_val + 1.25)
    let rwf_get = rwf_w.get()
    rwf_w.unlock()
    let rr2 = rwf.read()
    println("rwf={} w={} now={}", rwf_val, rwf_get, rr2.get())
    rr2.unlock()

    let rws = RwLock::new("s")
    let rws_r = rws.read()
    let sread = rws_r.get()
    rws_r.unlock()
    var rws_w = rws.write()
    rws_w.set(sread + "!")
    rws_w.unlock()
    let rws_r2 = rws.read()
    println("rws={} now={}", sread, rws_r2.get())
    rws_r2.unlock()

    let rwp = RwLock::new(Point { x: 3, y: 4 })
    let rwp_r = rwp.read()
    let p0 = rwp_r.get()
    rwp_r.unlock()
    var rwp_w = rwp.write()
    var p1 = rwp_w.get()
    p1.x = 30
    rwp_w.set(p1)
    rwp_w.unlock()
    let rwp_r2 = rwp.read()
    println("rwp={} now={}", p0, rwp_r2.get())
    rwp_r2.unlock()

    // Guard copy: copies share the lock pointer and never re-lock.
    let m = Mutex::new(Point { x: 1, y: 2 })
    var g = m.lock()
    let gcopy = g
    var q = gcopy.get()
    q.x = 5
    let g2 = g.get()
    println("guard_copy={} {}", g2, gcopy.get())
    gcopy.unlock()
    let alias = m
    let ag = alias.lock()
    println("alias_guard={}", ag.get())
    ag.unlock()
}
