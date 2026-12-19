// Atomic counters shared across threads: fetch_add / fetch_sub return the
// previous value, wrap at each atomic's width, and never lose an update.
fn main() {
    let counter = AtomicUsize::new(100)
    var hs: Array<JoinHandle> = []
    for w in 0..4 {
        hs.push(spawn(|| {
                for i in 0..250 {
                    counter.fetch_add(1, Ordering::Relaxed);
                }
                for i in 0..50 {
                    counter.fetch_sub(1, Ordering::Relaxed);
                }
            }))
    }
    for h in hs { h.join() }
    println("counter {}", counter.load(Ordering::SeqCst))

    let u8c = AtomicU8::new(250)
    let t1 = spawn(|| {
            for i in 0..10 {
                u8c.fetch_add(1, Ordering::Release);
            }
        })
    t1.join()
    println("u8 {}", u8c.load(Ordering::Acquire))

    let u16c = AtomicU16::new(65535)
    let p16 = u16c.fetch_add(1, Ordering::AcqRel)
    println("u16 {} {}", p16, u16c.load(Ordering::Relaxed))

    let u32c = AtomicU32::new(0)
    let p32 = u32c.fetch_add(5, Ordering::SeqCst)
    let s32 = u32c.fetch_sub(3, Ordering::Relaxed)
    println("u32 {} {} {}", p32, s32, u32c.load(Ordering::SeqCst))

    let u64c = AtomicU64::new(4294967296)
    let p64 = u64c.fetch_add(4294967296, Ordering::Relaxed)
    println("u64 {} {}", p64, u64c.load(Ordering::Relaxed))

    // The returned previous values are sequential even without any lock.
    let seq = AtomicUsize::new(0)
    var sum = 0
    for i in 0..5 {
        sum = sum + seq.fetch_add(1, Ordering::AcqRel)
    }
    println("prev {} final {}", sum, seq.load(Ordering::Relaxed))

    // fetch_and / fetch_or / fetch_xor on the unsigned atomics.
    let bits = AtomicU32::new(0xF0)
    let a1 = bits.fetch_and(0x3C, Ordering::Relaxed)
    let a2 = bits.fetch_or(0x03, Ordering::Release)
    let a3 = bits.fetch_xor(0x11, Ordering::SeqCst)
    println("bits {} {} {} -> {}", a1, a2, a3, bits.load(Ordering::Acquire))
}
