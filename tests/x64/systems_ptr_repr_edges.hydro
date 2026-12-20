// Raw pointer / volatile / repr layout edge cases (x64 systems slice):
// packed and aligned field mutation through pointer offsets, nested repr
// structs, negative pointer offsets, cast roundtrips, aggregate deref clone
// semantics, pointers in aggregates/generics/closures, and struct
// equality/formatting/pattern matching/clone through the repr layout.
#[repr(C)]
struct Header { kind: Int, flags: Bool, size: Int }

#[repr(packed)]
struct Packed { flag: Bool, value: Int, tag: Bool }

#[repr(C, align(16))]
struct Aligned16 { a: Bool, b: Int }

#[repr(align(32))]
struct Aligned32 { x: Int, y: Int }

#[repr(C)]
struct Nested { head: Header, tail: Packed, unit: Unit }

#[repr(C)]
struct GenericPair<T> { left: T, right: T }

#[repr(C)]
struct CPtr { flag: Bool, p: *const Int, n: Int }

struct PtrBox { p: *const Int, tag: String }

struct DefaultLayout { a: Bool, b: Int }

fn unit_val() {}

fn read_or<T>(p: *const T, fallback: T) -> T {
    unsafe {
        if p.is_null() { fallback } else {*p }
    }
}

fn ptr_id(p: *const Int) -> *const Int { p }

fn main() {
    println("sizes {} {} {} {}", size_of::<Header>(), size_of::<Packed>(), size_of::<Aligned16>(), size_of::<Aligned32>())
    println("aligns {} {} {} {}", align_of::<Header>(), align_of::<Packed>(), align_of::<Aligned16>(), align_of::<Aligned32>())
    println("offsets {} {} {} {} {}", offset_of::<Header>("kind"), offset_of::<Header>("flags"), offset_of::<Header>("size"), offset_of::<Packed>("value"), offset_of::<Packed>("tag"))
    println("nested {} {} {} {} {}", size_of::<Nested>(), align_of::<Nested>(), offset_of::<Nested>("head"), offset_of::<Nested>("tail"), offset_of::<Nested>("unit"))
    println("generic {} {} {} {} {}", size_of::<GenericPair<Bool>>(), offset_of::<GenericPair<Bool>>("right"), size_of::<GenericPair<Int>>(), offset_of::<GenericPair<Int>>("right"), align_of::<GenericPair<Int>>())
    println("default {} {} {} {}", size_of::<DefaultLayout>(), align_of::<DefaultLayout>(), offset_of::<DefaultLayout>("a"), offset_of::<DefaultLayout>("b"))

    // --- repr(C) field mutation through pointer offsets ---
    var h = Header { kind: 1, flags: false, size: 10 }
    unsafe {
        let base: *mut Int = addr_of_mut(h.kind)
        *base = 2
        let fb: *mut Bool = (base as *mut Bool).byte_add(offset_of::<Header>("flags"))
        *fb = true
        let sp: *mut Int = base.byte_add(offset_of::<Header>("size"))
        *sp = 64
        let slot: *const *const Header = addr_of(h) as *const *const Header
        let handle = *slot
        let off_match = ( (addr_of(h.flags) as Int) - (handle as Int)) == offset_of::<Header>("flags")
        println("header {} {} {} offmatch {}", h.kind, h.flags, h.size, off_match)
        println("hdrfmt {}", h)
    }

    // --- repr(packed): unaligned 8-byte field access and Bool bytes ---
    var p = Packed { flag: true, value: 7, tag: false }
    unsafe {
        let b0: *mut Bool = addr_of_mut(p.flag)
        let vp: *mut Int = (b0 as *mut Bool as *mut Int).byte_add(offset_of::<Packed>("value"))
        *vp = 70
        *vp += 5
        let tp: *mut Bool = b0.byte_add(offset_of::<Packed>("tag"))
        *tp = true
        let raw = *vp
        println("packed {} {} {} raw {}", p.flag, p.value, p.tag, raw)
        let pp: *mut Packed = addr_of_mut(p)
        let diff = (pp.add(2) as Int) - (pp as Int)
        let bp: *const Bool = addr_of(p.flag)
        let bdiff = (bp.add(3) as Int) - (bp as Int)
        println("scale {} {} {}", diff == 2 * size_of::<Packed>(), bdiff == 3, size_of::<Packed>() == 10)
    }

    // --- repr(align(N)) fields ---
    var al = Aligned16 { a: false, b: 5 }
    unsafe {
        let ap: *mut Bool = addr_of_mut(al.a)
        *ap = true
        let bp: *mut Int = ap.byte_add(offset_of::<Aligned16>("b")) as *mut Int
        *bp = 55
        println("aligned {} {} {} {}", al.a, al.b, *ap, *bp)
    }
    var a32 = Aligned32 { x: 1, y: 2 }
    unsafe {
        let xp: *mut Int = addr_of_mut(a32.x)
        let yp: *mut Int = addr_of_mut(a32.y)
        *yp = 22
        println("aligned32 {} {} {} {}", a32.x, a32.y, (yp as Int) - (xp as Int), size_of::<Aligned32>())
    }

    // --- nested repr structs ---
    var n = Nested {
        head: Header { kind: 1, flags: false, size: 2 },
        tail: Packed { flag: false, value: 3, tag: false },
        unit: unit_val(),
    }
    unsafe {
        let hp: *mut Int = addr_of_mut(n.head.size)
        *hp = 44
        let vp: *mut Int = addr_of_mut(n.tail.value)
        *vp = 33
        println("nested {} {} {} {}", n.head.size, n.tail.value, n.head.kind, n.tail.flag)
    }

    // --- repr(C) struct: equality / formatting / clone / pattern ---
    var f1 = Packed { flag: true, value: 123, tag: false }
    let f2 = f1
    println("fmt {}", f1)
    println("eq {} {} {}", f1 == f2, f1 == Packed { flag: false, value: 123, tag: false }, f1 == f2)
    match f1 {
        Packed { flag, value, tag } => { println("pat {} {} {}", flag, value, tag) }
    }

    // --- array of repr structs clones each element using its layout ---
    var hs: Array<Header> = [
        Header { kind: 1, flags: false, size: 1 },
        Header { kind: 2, flags: true, size: 2 },
    ]
    let hs2 = hs
    unsafe {
        let kp: *mut Int = addr_of_mut(hs[0].kind)
        *kp = 9
    }
    println("arrstruct {} {} {}", hs[0].kind, hs2[0].kind, hs[1].size)

    // --- Box of repr struct: value semantics + formatting ---
    let bh: Box<Header> = Box::new(Header { kind: 4, flags: true, size: 5 })
    var bh2 = bh
    bh2.set(Header { kind: 6, flags: false, size: 7 })
    println("boxstruct {} {} {} | {}", bh.get().kind, bh2.get().kind, bh2.get().size, bh)

    // --- generic repr(C) struct runtime + pattern ---
    var gp = GenericPair { left: true, right: false }
    let gp2 = gp
    println("gpair {} {} {}", gp2.left, gp2.right, gp == gp2)
    match gp2 {
        GenericPair { left, right } => { println("gpat {} {}", left, right) }
    }

    // --- pointer casts, negative offsets, roundtrips ---
    var xs = [10, 20, 30, 40]
    unsafe {
        let p3: *mut Int = addr_of_mut(xs[3])
        let p1 = p3.sub(2)
        let p2 = p3.offset(-1)
        let p0 = p3.byte_sub(3 * 8)
        println("neg {} {} {}", *p1, *p2, *p0)
        let addr = p3 as Int
        let back = addr as *mut Int
        let neg: Int = -1
        let bad = neg as *mut Int
        println("cast {} {} {}", back == p3, (bad as Int) == -1, bad.is_null())
        let q: *const Bool = p3 as *const Int as *const Bool
        let r = q as *mut Int
        println("ptrcast {} {}", r == p3, (q as Int) == (p3 as Int))
        let cq: *const Int = p3
        let z: *const Int = 0 as *const Int
        println("coerce {} {}", cq == p3, z.is_null())
        println("null {} {}", p3.is_null(), q.is_null())
    }

    // --- pointer to Unit: arithmetic is a no-op ---
    let u = unit_val()
    unsafe {
        let up: *const Unit = addr_of(u)
        println("unitptr {} {}", up.add(7).sub(3).offset(-5) == up, up.byte_add(100) == up)
    }

    // --- *p read/write/read()/write() and aggregate clone semantics ---
    var a = 11
    var b = 22
    unsafe {
        let pa: *const Int = addr_of(a)
        let pb: *const Int = addr_of(b)
        let ppa: *const *const Int = addr_of(pa)
        println("deref2 {} {} {}", **ppa, *ppa == pa, (*ppa).read())
        let pma: *mut Int = addr_of_mut(a)
        *pma += 4
        pma.write(20)
        let r1 = pma.read()
        let cptr = ptr_id(pma)
        println("rw {} {} {} {} {}", a, r1, read_or(pa,-1), cptr == pa, *cptr)
        let z: *const Int = 0 as *const Int
        println("read_or {}", read_or(z, 77))
    }
    var s = Header { kind: 5, flags: true, size: 9 }
    unsafe {
        let sp2: *mut Header = addr_of_mut(s)
        let copy = *sp2
        *sp2 = Header { kind: 6, flags: false, size: 10 }
        println("clone {} {} {} {}", copy.kind, copy.flags, copy.size, s.kind)
        let rd = sp2.read()
        *sp2 = Header { kind: 7, flags: true, size: 11 }
        println("readclone {} {} {}", rd.kind, s.kind, sp2.read().kind)
        sp2.write(Header { kind: 8, flags: true, size: 12 })
        println("writeagg {} {} {}", s.kind, s.flags, s.size)
    }

    // --- volatile Bool/Int/Float and aggregate access ---
    var byte = false
    var word = 0
    var fl = 0.0
    unsafe {
        let bp: *mut Bool = addr_of_mut(byte)
        bp.write_volatile(true)
        let v1 = bp.read_volatile()
        bp.write_volatile(false)
        let v2 = bp.read_volatile()
        let wp: *mut Int = addr_of_mut(word)
        wp.write_volatile(123)
        let w = wp.read_volatile()
        let fp: *mut Float = addr_of_mut(fl)
        fp.write_volatile(2.5)
        let f = fp.read_volatile()
        println("vol {} {} {} {} {}", v1, v2, w, f, byte)
    }
    var pk = Packed { flag: false, value: 1, tag: false }
    unsafe {
        let fp2: *mut Bool = addr_of_mut(pk.flag)
        fp2.write_volatile(true)
        let vp2: *mut Int = addr_of_mut(pk.value)
        vp2.write_volatile(321)
        println("volpacked {} {}", pk.flag, vp2.read_volatile())
        let vp3: *mut Packed = addr_of_mut(pk)
        vp3.write_volatile(Packed { flag: false, value: 654, tag: true })
        let copy = vp3.read_volatile()
        vp3.write_volatile(Packed { flag: true, value: 1, tag: false })
        println("volagg {} {} {} {}", copy.flag, copy.value, copy.tag, pk.value)
    }

    // --- addr_of_mut on array element and *p place ---
    var arr = [1, 2, 3]
    unsafe {
        let ep: *mut Int = addr_of_mut(arr[1])
        let base: *mut Int = addr_of_mut(arr[0])
        let ep2: *mut Int = base.add(1)
        *ep2 = 22
        let selfp: *mut Int = addr_of_mut(*ep2)
        let same = (addr_of(*ep2) as Int) == (ep as Int)
        println("arraddr {} {} {} {}", ep == ep2, *ep, selfp == ep2, same)
    }
    println("arr {}", arr)

    // --- pointers in structs / aggregates / closures / maps / box / option ---
    let c1 = CPtr { flag: true, p: addr_of(xs[0]), n: 5 }
    let c2 = c1
    println("cptr {} {} {} {}", c1.flag, c1.p == c2.p, c1.n, c2.n)
    match c2 {
        CPtr { flag, p, n } => { println("cpat {} {} {}", flag, p == c1.p, n) }
    }
    let pb1 = PtrBox { p: addr_of(xs[0]), tag: "a" }
    let pb2 = PtrBox { p: addr_of(xs[0]), tag: "a" }
    let pb3 = PtrBox { p: addr_of(xs[1]), tag: "a" }
    println("ptreq {} {} {}", pb1 == pb2, pb1 == pb3, pb1.p == addr_of(xs[0]))

    let arrp: Array<*const Int> = [addr_of(xs[0]), addr_of(xs[1])]
    let arrp2 = arrp
    unsafe {
        println("arrp {} {} {}", *arrp2[0], *arrp2[1], arrp2[0] == addr_of(xs[0]))
    }
    let mp: Map<String, *const Int> = Map { "a": addr_of(xs[0]) }
    println("map p {}", mp["a"] == addr_of(xs[0]))
    let bx: Box<*mut Int> = Box::new(addr_of_mut(xs[0]))
    let bx2 = bx
    unsafe {
        *bx2.get() = 99
    }
    println("boxp {}", xs[0])
    let cap: *const Int = addr_of(xs[2])
    let read_cap = || unsafe {*cap }
    println("cap {}", read_cap())
    let opt: Option<*const Int> = Option::Some(addr_of(xs[0]))
    let opt2 = opt
    match opt2 {
        Option::Some(p) => { let v = unsafe {*p }; println("optp {}", v) }
        Option::None => { println("optp none") }
    }
}
