// Atomic edge cases across all widths: truncation, wrapping, zero-extension,
// fetch_* old values, CAS success/failure Result values, every Ordering
// constant, fences (constant and dynamic), atomics in repr(C) structs /
// arrays / generics, and dynamic ordering values on valid paths.
#[repr(C)]
struct AtomicFields { flag: AtomicBool, byte: AtomicU8, tail: Bool }

struct AtomicGeneric<T> { tag: T, counter: AtomicUsize }

fn res_str(r: Result<Int, Int>) -> String {
    match r {
        Result::Ok(v) => { "Ok(" + str(v) + ")" }
        Result::Err(v) => { "Err(" + str(v) + ")" }
    }
}

fn bool_u8() {
    // --- AtomicBool: bool values only; swap/CAS/weak ---
    let b = AtomicBool::new(false)
    println("bool {} {} {}", b.load(Ordering::Relaxed), b.swap(true, Ordering::AcqRel), b.load(Ordering::SeqCst))
    b.store(false, Ordering::Release)
    println("bool2 {} {}", b.load(Ordering::Acquire), b.load(Ordering::Relaxed))
    let b1 = b.compare_exchange(true, true, Ordering::AcqRel, Ordering::Relaxed)
    let b2 = b.compare_exchange(false, true, Ordering::SeqCst, Ordering::Acquire)
    let b3 = b.compare_exchange_weak(false, false, Ordering::Relaxed, Ordering::Relaxed)
    println("boolcas {} {} {}", b1.is_ok(), b2.is_ok(), b3.is_err())
    match b2 {
        Result::Ok(v) => { println("b2 ok {}", v) }
        Result::Err(v) => { println("b2 err {}", v) }
    }

    // --- AtomicU8: truncation / wrap / zero-extension ---
    let u8a = AtomicU8::new(250)
    let a1 = u8a.fetch_add(10, Ordering::Relaxed)
    let a2 = u8a.fetch_sub(10, Ordering::Relaxed)
    let a3 = u8a.fetch_and(0x0F, Ordering::Acquire)
    let a4 = u8a.fetch_or(0x30, Ordering::Release)
    let a5 = u8a.fetch_xor(0xFF, Ordering::AcqRel)
    println("u8 ops {} {} {} {} {} -> {}", a1, a2, a3, a4, a5, u8a.load(Ordering::SeqCst))
    println("u8 swap {} -> {}", u8a.swap(300, Ordering::SeqCst), u8a.load(Ordering::Relaxed))
    u8a.store(-1, Ordering::Release)
    println("u8 store-1 {}", u8a.load(Ordering::Acquire))
    let u8c1 = u8a.compare_exchange(261, 300, Ordering::AcqRel, Ordering::Relaxed)
    println("u8 cas1 {} {}", res_str(u8c1), u8a.load(Ordering::Relaxed))
    let u8c2 = u8a.compare_exchange(255, 300, Ordering::SeqCst, Ordering::Acquire)
    println("u8 cas2 {} {}", res_str(u8c2), u8a.load(Ordering::Relaxed))
    let u8z = AtomicU8::new(0)
    let u8z1 = u8z.fetch_sub(1, Ordering::Relaxed)
    let u8z2 = u8z.fetch_sub(1, Ordering::AcqRel)
    let u8z3 = u8z.fetch_add(257, Ordering::Release)
    println("u8 wrap {} {} {} -> {}", u8z1, u8z2, u8z3, u8z.load(Ordering::Relaxed))
}

fn u16_u32() {
    // --- AtomicU16: truncation / wrap / zero-extension ---
    let u16a = AtomicU16::new(65530)
    let s1 = u16a.fetch_add(10, Ordering::Relaxed)
    let s2 = u16a.fetch_sub(10, Ordering::Release)
    let s3 = u16a.fetch_and(0xFF00, Ordering::Acquire)
    let s4 = u16a.fetch_or(0x000A, Ordering::AcqRel)
    let s5 = u16a.fetch_xor(0x0FFF, Ordering::SeqCst)
    println("u16 ops {} {} {} {} {} -> {}", s1, s2, s3, s4, s5, u16a.load(Ordering::Relaxed))
    println("u16 swap {} -> {}", u16a.swap(70000, Ordering::Release), u16a.load(Ordering::Relaxed))
    u16a.store(-1, Ordering::SeqCst)
    println("u16 store-1 {}", u16a.load(Ordering::Acquire))
    let u16c1 = u16a.compare_exchange(70000, 1, Ordering::AcqRel, Ordering::Relaxed)
    println("u16 cas1 {} {}", res_str(u16c1), u16a.load(Ordering::Relaxed))
    let u16c2 = u16a.compare_exchange(65535, 70000, Ordering::SeqCst, Ordering::SeqCst)
    println("u16 cas2 {} {}", res_str(u16c2), u16a.load(Ordering::Relaxed))
    let u16z = AtomicU16::new(0)
    println("u16 wrap {} {}", u16z.fetch_sub(1, Ordering::Relaxed), u16z.load(Ordering::Relaxed))

    // --- AtomicU32: truncation / wrap / zero-extension ---
    let u32a = AtomicU32::new(4294967290)
    let t1 = u32a.fetch_add(10, Ordering::Relaxed)
    let t2 = u32a.fetch_sub(5, Ordering::Acquire)
    let t3 = u32a.fetch_and(0xFF, Ordering::Release)
    let t4 = u32a.fetch_or(4294967296, Ordering::AcqRel)
    let t5 = u32a.fetch_xor(12884901936, Ordering::SeqCst)
    println("u32 ops {} {} {} {} {} -> {}", t1, t2, t3, t4, t5, u32a.load(Ordering::Relaxed))
    u32a.store(4294967296 + 5, Ordering::SeqCst)
    println("u32 trunc {}", u32a.load(Ordering::SeqCst))
    let u32c1 = u32a.compare_exchange(4294967301, 9, Ordering::AcqRel, Ordering::Relaxed)
    println("u32 cas1 {} {}", res_str(u32c1), u32a.load(Ordering::Relaxed))
    let u32c2 = u32a.compare_exchange_weak(9, 10, Ordering::SeqCst, Ordering::Acquire)
    let u32c3 = u32a.compare_exchange(11, 12, Ordering::Release, Ordering::Relaxed)
    println("u32 cas2 {} {} {}", res_str(u32c2), res_str(u32c3), u32a.load(Ordering::Relaxed))
    let u32z = AtomicU32::new(0)
    println("u32 wrap {} {}", u32z.fetch_sub(1, Ordering::Release), u32z.load(Ordering::Acquire))
}

fn u64_usize() {
    // --- AtomicU64 / AtomicUsize: full 64-bit patterns ---
    let u64a = AtomicU64::new(4294967296)
    let q1 = u64a.fetch_add(4294967296, Ordering::Relaxed)
    let q2 = u64a.fetch_or(1, Ordering::Acquire)
    let q3 = u64a.fetch_and(-4294967296, Ordering::Release)
    let q4 = u64a.fetch_xor(-1, Ordering::AcqRel)
    println("u64 ops {} {} {} {} -> {}", q1, q2, q3, q4, u64a.load(Ordering::SeqCst))
    u64a.store(-1, Ordering::SeqCst)
    println("u64 -1 {} {} {}", u64a.load(Ordering::Relaxed), u64a.fetch_add(1, Ordering::SeqCst), u64a.load(Ordering::Acquire))
    let u64c = u64a.compare_exchange(0,-2, Ordering::AcqRel, Ordering::Acquire)
    println("u64 cas1 {}", res_str(u64c))
    let u64d = u64a.compare_exchange(-2,-3, Ordering::SeqCst, Ordering::SeqCst)
    println("u64 cas2 {} {}", res_str(u64d), u64a.load(Ordering::Relaxed))

    let usa = AtomicUsize::new(0)
    let us1 = usa.fetch_add(5, Ordering::Relaxed)
    let us2 = usa.swap(42, Ordering::AcqRel)
    let us3 = usa.fetch_and(18, Ordering::Release)
    let us4 = usa.fetch_or(1, Ordering::Acquire)
    let us5 = usa.fetch_xor(2, Ordering::SeqCst)
    println("usize {} {} {} {} {} -> {}", us1, us2, us3, us4, us5, usa.load(Ordering::SeqCst))
}

fn ordering_cases() {
    // --- every Ordering constant on load/store/swap/fetch/CAS ---
    let o = AtomicU16::new(7)
    println("ordl {} {} {}", o.load(Ordering::Relaxed), o.load(Ordering::Acquire), o.load(Ordering::SeqCst))
    o.store(8, Ordering::Relaxed)
    o.store(9, Ordering::Release)
    o.store(10, Ordering::SeqCst)
    println("ords {} {}", o.swap(11, Ordering::Relaxed), o.load(Ordering::Relaxed))
    let o2 = AtomicU16::new(20)
    let r1 = o2.fetch_add(1, Ordering::Acquire)
    let r2 = o2.fetch_sub(1, Ordering::Release)
    let r3 = o2.fetch_and(28, Ordering::AcqRel)
    let r4 = o2.fetch_or(3, Ordering::SeqCst)
    let r5 = o2.fetch_xor(1, Ordering::Relaxed)
    println("ordrmw {} {} {} {} {} -> {}", r1, r2, r3, r4, r5, o2.load(Ordering::Relaxed))
    let o3 = AtomicU16::new(40)
    let c1 = o3.compare_exchange(40, 41, Ordering::Relaxed, Ordering::Relaxed)
    let c2 = o3.compare_exchange(41, 42, Ordering::Acquire, Ordering::Acquire)
    let c3 = o3.compare_exchange(42, 43, Ordering::Release, Ordering::Relaxed)
    let c4 = o3.compare_exchange(43, 44, Ordering::AcqRel, Ordering::Acquire)
    let c5 = o3.compare_exchange(44, 45, Ordering::SeqCst, Ordering::SeqCst)
    let c6 = o3.compare_exchange_weak(44, 46, Ordering::SeqCst, Ordering::Relaxed)
    println("ordcas {} {} {} {} {} {}", res_str(c1), res_str(c2), res_str(c3), res_str(c4), res_str(c5), res_str(c6))
    println("ordfinal {}", o3.load(Ordering::SeqCst))

    // --- dynamic Ordering values (valid paths) ---
    let dynl: Ordering = Ordering::Acquire
    let dyns: Ordering = Ordering::Release
    let dynr: Ordering = Ordering::AcqRel
    let dync: Ordering = Ordering::SeqCst
    let dynz: Ordering = Ordering::Relaxed
    let dl = AtomicU8::new(3)
    let d1 = dl.load(dynz)
    let d2 = dl.load(dynl)
    let d3 = dl.swap(4, dynr)
    let d4 = dl.load(dync)
    dl.store(5, dyns)
    let d5 = dl.load(dynl)
    let dc1 = dl.compare_exchange(5, 6, dync, dynz)
    let dc2 = dl.compare_exchange(6, 7, dynr, dynl)
    let d6 = dl.fetch_add(2, dynr)
    let d7 = dl.fetch_sub(1, dync)
    println("dyn {} {} {} {} {} {} {} -> {} {}", d1, d2, d3, d4, d5, res_str(dc1), res_str(dc2), d6, d7)
    println("dynfinal {}", dl.load(Ordering::SeqCst))
}

fn fence_cases() {
    // --- fences: constants, dynamic, compiler_fence ---
    fence(Ordering::Relaxed)
    fence(Ordering::Acquire)
    fence(Ordering::Release)
    fence(Ordering::AcqRel)
    fence(Ordering::SeqCst)
    compiler_fence(Ordering::Relaxed)
    compiler_fence(Ordering::Acquire)
    compiler_fence(Ordering::Release)
    compiler_fence(Ordering::AcqRel)
    compiler_fence(Ordering::SeqCst)
    let fo1: Ordering = Ordering::Release
    let fo2: Ordering = Ordering::Acquire
    let fo3: Ordering = Ordering::AcqRel
    let fo4: Ordering = Ordering::Relaxed
    fence(fo1)
    fence(fo2)
    fence(fo3)
    fence(fo4)
    compiler_fence(fo1)
    compiler_fence(fo2)
    compiler_fence(fo3)
    compiler_fence(fo4)
    println("fences ok")
}

fn handle_cases() {
    // --- atomics in repr(C) structs / generics / arrays ---
    let af = AtomicFields { flag: AtomicBool::new(true), byte: AtomicU8::new(255), tail: false }
    let af2 = af
    af2.byte.fetch_add(2, Ordering::Relaxed)
    af.flag.store(false, Ordering::Release)
    println("af {} {} {} {}", af.flag.load(Ordering::Acquire), af2.byte.load(Ordering::Relaxed), af2.tail, offset_of::<AtomicFields>("tail"))

    let ag = AtomicGeneric { tag: "t", counter: AtomicUsize::new(5) }
    let ag2 = ag
    ag2.counter.fetch_add(3, Ordering::AcqRel)
    println("ag {} {} {}", ag.counter.load(Ordering::Relaxed), ag2.counter.load(Ordering::Relaxed), ag2.tag)

    let aa: Array<AtomicU8> = [AtomicU8::new(250), AtomicU8::new(1)]
    let aa2 = aa
    aa2[0].fetch_add(10, Ordering::Relaxed)
    aa2[1].swap(9, Ordering::Release)
    println("aa {} {}", aa[0].load(Ordering::Relaxed), aa[1].load(Ordering::Relaxed))
}

fn main() {
    println("lay {} {} {}", size_of::<AtomicFields>(), offset_of::<AtomicFields>("byte"), offset_of::<AtomicFields>("tail"))
    println("lay2 {} {} {}", size_of::<AtomicU8>(), align_of::<AtomicUsize>(), size_of::<Ordering>())
    bool_u8()
    u16_u32()
    u64_usize()
    ordering_cases()
    fence_cases()
    handle_cases()
}
