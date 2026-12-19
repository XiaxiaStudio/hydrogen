// Atomic widths and wrapping: AtomicBool is 1 byte (0/1), AtomicU8 1 byte,
// AtomicU16 2 bytes, AtomicU32 4 bytes, AtomicU64/AtomicUsize 8 bytes.
// Stores/new/swap/CAS new values/fetch operands are truncated to the width;
// loads zero-extend (so AtomicU64 can read back the negative Int bit pattern).
fn main() {
    let b = AtomicBool::new(false)
    println("bool load {} swap {}", b.load(Ordering::Relaxed), b.swap(true, Ordering::AcqRel))
    b.store(false, Ordering::Release)
    println("bool {} {}", b.load(Ordering::Acquire), b.load(Ordering::SeqCst))
    let bcas = b.compare_exchange(true, true, Ordering::AcqRel, Ordering::Relaxed)
    match bcas {
        Result::Ok(v) => { println("bool ok {}", v) }
        Result::Err(v) => { println("bool err {}", v) }
    }

    let u8a = AtomicU8::new(250)
    let p8 = u8a.fetch_add(10, Ordering::Relaxed)
    let l8 = u8a.load(Ordering::Relaxed)
    let s8 = u8a.swap(7, Ordering::SeqCst)
    println("u8 {} {} {} {}", p8, l8, s8, u8a.load(Ordering::Relaxed))
    u8a.store(300, Ordering::Relaxed)
    println("u8 store300 {}", u8a.load(Ordering::Relaxed))

    let u16a = AtomicU16::new(65530)
    let p16 = u16a.fetch_add(10, Ordering::AcqRel)
    let l16 = u16a.load(Ordering::Relaxed)
    let s16 = u16a.swap(70000, Ordering::Release)
    println("u16 {} {} {}", p16, l16, s16)
    println("u16 swap {}", u16a.load(Ordering::Relaxed))
    u16a.store(-1, Ordering::SeqCst)
    println("u16 store-1 {}", u16a.load(Ordering::Relaxed))

    let u32a = AtomicU32::new(4294967290)
    let p32 = u32a.fetch_add(10, Ordering::Relaxed)
    let s32 = u32a.fetch_sub(5, Ordering::Release)
    println("u32 {} {} {}", p32, u32a.load(Ordering::Relaxed), s32)
    u32a.store(-1, Ordering::Relaxed)
    println("u32 store-1 {}", u32a.load(Ordering::Acquire))
    u32a.store(4294967296 + 5, Ordering::Relaxed)
    println("u32 trunc {}", u32a.load(Ordering::Relaxed))

    let u64a = AtomicU64::new(4294967296)
    println("u64 {} {} {}", u64a.load(Ordering::Relaxed), u64a.fetch_add(4294967296, Ordering::AcqRel), u64a.load(Ordering::Relaxed))
    u64a.store(-1, Ordering::Release)
    let hi = u64a.load(Ordering::Acquire)
    let wrap = u64a.fetch_add(1, Ordering::SeqCst)
    println("u64 {} {} {}", hi, wrap, u64a.load(Ordering::Relaxed))

    let ua = AtomicUsize::new(0)
    let us1 = ua.swap(42, Ordering::AcqRel)
    let us2 = ua.load(Ordering::Acquire)
    println("usize {} {} {}", us1, us2, ua.fetch_add(6, Ordering::Relaxed))
    let ua1 = ua.fetch_and(18, Ordering::Relaxed)
    let ua2 = ua.fetch_or(1, Ordering::Release)
    let ua3 = ua.fetch_xor(2, Ordering::SeqCst)
    println("usize bits {} {} {}", ua1, ua2, ua3)
    println("usize final {}", ua.load(Ordering::Relaxed))

    // CAS expected values are truncated to the width too: 261 & 0xFF == 5.
    let c8 = AtomicU8::new(5)
    let rc = c8.compare_exchange(261, 9, Ordering::SeqCst, Ordering::Acquire)
    match rc {
        Result::Ok(v) => { println("cas trunc ok {} -> {}", v, c8.load(Ordering::Relaxed)) }
        Result::Err(v) => { println("cas trunc err {}", v) }
    }
}
