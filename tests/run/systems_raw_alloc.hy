// raw_alloc / raw_free: direct mmap/munmap memory for custom allocators.
// Guarantees: non-null result is 16-byte aligned and zero-initialized; size
// is in bytes; size <= 0 returns null; raw_free(null, ...) is a no-op.
fn main() {
    unsafe {
        let p = raw_alloc(100)
        let q = raw_alloc(4096)
        println("nonnull {} {}",!p.is_null(),!q.is_null())
        println("distinct {}", (p as Int) != (q as Int))
        println("align {} {}", (p as Int) % 16, (q as Int) % 16)

        // Zero-initialized: first 8-byte words of both blocks are 0.
        let pw: *mut Int = p as *mut Int
        let qw: *mut Int = q as *mut Int
        println("zero {} {} {} {}", *pw, *(pw.byte_add(8)), *qw, *(qw.byte_add(4088)))

        // 8-byte writes through a *mut Int overlay.
        *pw = 12345
        *pw.byte_add(8) = -7
        *(qw.byte_add(4088)) = 99
        println("words {} {} {}", *pw, *(pw.byte_add(8)), *(qw.byte_add(4088)))

        // Byte view: *mut Bool is H's 1-byte pointer (ldrb/strb). 12345 is
        // 0x3039, so byte 0 is 0x39 = 57 and byte 1 is 0x30 = 48.
        let pb: *mut Bool = p
        println("bytes {} {} {}", (*pb).to_int(), (*pb.byte_add(1)).to_int(), (*pb.byte_add(8)).to_int())
        *(pb.byte_add(2)) = true
        println("byte2 {}", (*pb.byte_add(2)).to_int())

        raw_free(p, 100)
        raw_free(q, 4096)
        raw_free(0 as *mut Bool, 0)
        println("freed")

        // Degenerate sizes return null rather than panicking.
        let z = raw_alloc(0)
        let neg = raw_alloc(-5)
        println("null {} {}", z.is_null(), neg.is_null())
    }
}
