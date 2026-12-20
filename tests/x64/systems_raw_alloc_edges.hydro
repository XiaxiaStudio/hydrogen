// raw_alloc/raw_free edge cases: alignment, zero-initialization, byte and Int
// round-trips across page boundaries, degenerate sizes returning null and
// null raw_free as a no-op.
fn main() {
    unsafe {
        let sizes = [1, 15, 16, 17, 4095, 4096, 4097]
        let count = sizes.len()
        var nonnull = true
        var aligned = true
        var zeroed = true
        var round = true
        var i = 0
        while i < count {
            let n = sizes[i]
            let p = raw_alloc(n)
            if p.is_null() {
                nonnull = false
            } else {
                if (p as Int) % 16 != 0 {
                    aligned = false
                }
                let pb: *mut Bool = p
                if (*pb).to_int() != 0 {
                    zeroed = false
                }
                if (*(pb.byte_add(n - 1))).to_int() != 0 {
                    zeroed = false
                }
                *pb = true
                *(pb.byte_add(n - 1)) = true
                if (*pb).to_int() != 1 {
                    round = false
                }
                if (*(pb.byte_add(n - 1))).to_int() != 1 {
                    round = false
                }
            }
            raw_free(p, n)
            i += 1
        }
        println("sizes {} {} {} {}", nonnull, aligned, zeroed, round)

        // Large page-rounded block: every Int word is zero, round-trip values.
        let big = raw_alloc(100000)
        let words: *mut Int = big as *mut Int
        let n = 100000 / 8
        var allzero = !big.is_null()
        var j = 0
        while j < n {
            if *(words.add(j)) != 0 {
                allzero = false
            }
            j += 1
        }
        *words = -123456789
        *(words.add(n - 1)) = 42
        let back = *words * 1000 + *(words.add(n - 1))
        println("big {} {} {}",!big.is_null(), allzero, back)
        raw_free(big, 100000)

        // Degenerate sizes return null rather than panicking (including a
        // size above the 1 TiB limit, which must not call mmap).
        let z0 = raw_alloc(0)
        let zneg = raw_alloc(-100)
        let zhuge = raw_alloc(1099511627777)
        println("null {} {} {}", z0.is_null(), zneg.is_null(), zhuge.is_null())
        // Null raw_free is a no-op.
        raw_free(0 as *mut Bool, 0)
        raw_free(0 as *mut Bool, 123)
        println("done")
    }
}
