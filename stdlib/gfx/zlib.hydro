// Checksums and a self-contained zlib/DEFLATE codec (pure H) for the gfx library.
//
//   gfx_crc32 / gfx_crc32_update     CRC-32 (IEEE 802.3, poly 0xEDB88320)
//   gfx_adler32                      Adler-32
//   gfx_zlib_compress_stored         zlib stream using stored (uncompressed) blocks
//   gfx_zlib_inflate                 zlib/DEFLATE decoder: stored + fixed + dynamic Huffman
//
// The decoder is written in the style of Mark Adler's puff.c: canonical
// Huffman decoding with bit-at-a-time lookup, no lookup tables.  It bounds
// its output to `expected_len` and verifies the Adler-32 trailer.

fn gfx_crc32_update(crc: Int, bytes: Array<Int>) -> Int {
    var c = crc
    for b in bytes {
        c = c ^ (b & 0xFF)
        var k = 0
        while k < 8 {
            if (c & 1) != 0 {
                c = (c >> 1) ^ 0xEDB88320
            } else {
                c = c >> 1
            }
            k += 1
        }
    }
    c
}

// CRC-32 of a byte array.
fn gfx_crc32(bytes: Array<Int>) -> Int {
    gfx_crc32_update(0xFFFFFFFF, bytes) ^ 0xFFFFFFFF
}

// CRC-32 of two byte arrays concatenated.
fn gfx_crc32_parts(a: Array<Int>, b: Array<Int>) -> Int {
    let c = gfx_crc32_update(0xFFFFFFFF, a)
    gfx_crc32_update(c, b) ^ 0xFFFFFFFF
}

// Adler-32 of a byte array.
fn gfx_adler32(bytes: Array<Int>) -> Int {
    var s1 = 1
    var s2 = 0
    for b in bytes {
        s1 = (s1 + (b & 0xFF)) % 65521
        s2 = (s2 + s1) % 65521
    }
    (s2 << 16) | s1
}

// zlib stream of stored (uncompressed) DEFLATE blocks.  Always valid input for
// gfx_zlib_inflate and for any standard zlib decoder.  Output is deterministic.
fn gfx_zlib_compress_stored(data: Array<Int>) -> Array<Int> {
    var out: Array<Int> = [0x78, 0x01]
    let n = data.len()
    var off = 0
    loop {
        let remain = n - off
        let chunk = min(65535, remain)
        let last = chunk >= remain
        out.push(if last { 1 } else { 0 })
        out.push(chunk & 0xFF)
        out.push( (chunk >> 8) & 0xFF)
        let nlen = (~chunk) & 0xFFFF
        out.push(nlen & 0xFF)
        out.push( (nlen >> 8) & 0xFF)
        var i = 0
        while i < chunk {
            out.push(data[off + i] & 0xFF)
            i += 1
        }
        off += chunk
        if last {
            break
        }
    }
    let ad = gfx_adler32(data)
    out.push( (ad >> 24) & 0xFF)
    out.push( (ad >> 16) & 0xFF)
    out.push( (ad >> 8) & 0xFF)
    out.push(ad & 0xFF)
    out
}

// Result of reading n bits from a zlib stream (little-endian bit order).
struct GfxBitRead {
    value: Int,
    pos: Int,
    buf: Int,
    cnt: Int,
    ok: Bool,
}

fn gfx_br_bits(data: String, pos: Int, buf: Int, cnt: Int, n: Int) -> GfxBitRead {
    var p = pos
    var b = buf
    var c = cnt
    let len = data.len()
    if n < 0 || n > 24 {
        return GfxBitRead { value: 0, pos: pos, buf: buf, cnt: cnt, ok: false }
    }
    while c < n {
        if p >= len {
            return GfxBitRead { value: 0, pos: p, buf: b, cnt: c, ok: false }
        }
        b = b | (gfx_byte_value(data[p]) << c)
        p += 1
        c += 8
    }
    let v = b & ( (1 << n) - 1)
    GfxBitRead { value: v, pos: p, buf: b >> n, cnt: c - n, ok: true }
}

// Huffman table: counts[len] = number of codes of that length, symbols sorted
// by (length, symbol).  Built once per block.
struct GfxHuff {
    counts: Array<Int>,
    symbols: Array<Int>,
    maxbits: Int,
    ok: Bool,
}

fn gfx_huff_build(lengths: Array<Int>, n: Int, maxbits: Int) -> GfxHuff {
    var counts = filled_array(0, maxbits + 1)
    var symbols = filled_array(0, n)
    var ok = true
    var i = 0
    while i < n {
        let l = lengths[i]
        if l < 0 || l > maxbits {
            ok = false
        } else {
            counts[l] += 1
        }
        i += 1
    }
    if !ok {
        return GfxHuff { counts: counts, symbols: symbols, maxbits: maxbits, ok: false }
    }
    // Check for an over-subscribed code set.
    var left = 1
    var len = 1
    while len <= maxbits {
        left <<= 1
        left -= counts[len]
        if left < 0 {
            ok = false
        }
        len += 1
    }
    // Offsets for symbol placement.
    var offs = filled_array(0, maxbits + 1)
    var sum = 0
    var l2 = 1
    while l2 <= maxbits {
        offs[l2] = sum
        sum += counts[l2]
        l2 += 1
    }
    var s = 0
    while s < n {
        let l = lengths[s]
        if l > 0 && l <= maxbits {
            symbols[offs[l]] = s
            offs[l] += 1
        }
        s += 1
    }
    GfxHuff { counts: counts, symbols: symbols, maxbits: maxbits, ok: ok }
}

struct GfxHuffDec {
    symbol: Int,
    pos: Int,
    buf: Int,
    cnt: Int,
    ok: Bool,
}

// Decode one Huffman symbol, reading bits MSB-first as DEFLATE requires.
fn gfx_huff_decode(data: String, pos: Int, buf: Int, cnt: Int, h: GfxHuff) -> GfxHuffDec {
    var p = pos
    var b = buf
    var c = cnt
    let len = data.len()
    var code = 0
    var first = 0
    var index = 0
    var failed = false
    var sym = -1
    var bits = 1
    while bits <= h.maxbits {
        if c == 0 {
            if p >= len {
                failed = true
                break
            }
            b = gfx_byte_value(data[p])
            p += 1
            c = 8
        }
        let bit = b & 1
        b = b >> 1
        c -= 1
        code = code | bit
        let count = h.counts[bits]
        if code - count < first {
            sym = h.symbols[index + (code - first)]
            break
        }
        index += count
        first += count
        first = first << 1
        code = code << 1
        bits += 1
    }
    if sym < 0 {
        failed = true
    }
    GfxHuffDec { symbol: sym, pos: p, buf: b, cnt: c, ok:!failed }
}

// Fixed (static) Huffman tables from RFC 1951 section 3.2.6.
fn gfx_huff_fixed_lit() -> GfxHuff {
    var lengths = filled_array(0, 288)
    var i = 0
    while i < 144 {
        lengths[i] = 8
        i += 1
    }
    while i < 256 {
        lengths[i] = 9
        i += 1
    }
    while i < 280 {
        lengths[i] = 7
        i += 1
    }
    while i < 288 {
        lengths[i] = 8
        i += 1
    }
    gfx_huff_build(lengths, 288, 15)
}

fn gfx_huff_fixed_dist() -> GfxHuff {
    gfx_huff_build(filled_array(5, 32), 32, 15)
}

// Inflate raw DEFLATE data starting at byte `start`; returns the output bytes.
// `expected_len` is the exact expected output length (streams that produce
// more or fewer bytes are rejected).
fn gfx_deflate_inflate(data: String, start: Int, expected_len: Int) -> Result<Array<Int>, String> {
    let dlen = data.len()
    var pos = start
    var bitbuf = 0
    var bitcnt = 0
    var out: Array<Int> = []
    var final = false
    var err = ""
    var ok = true
    // Length and distance tables (RFC 1951 3.2.5).
    let len_base = [
        3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115,
        131, 163, 195, 227, 258,
    ]
    let len_extra = [
        0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0,
    ]
    let dist_base = [
        1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537,
        2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577,
    ]
    let dist_extra = [
        0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12,
        13, 13,
    ]

    while ok && !final {
        let h = gfx_br_bits(data, pos, bitbuf, bitcnt, 3)
        if !h.ok {
            err = "zlib: unexpected end of stream in block header"
            ok = false
            break
        }
        pos = h.pos
        bitbuf = h.buf
        bitcnt = h.cnt
        final = (h.value & 1) == 1
        let btype = (h.value >> 1) & 3
        if btype == 0 {
            // Stored block: discard partial byte, then LEN / NLEN.
            bitbuf = 0
            bitcnt = 0
            if pos + 4 > dlen {
                err = "zlib: truncated stored block header"
                ok = false
                break
            }
            let blen = gfx_byte_value(data[pos]) | (gfx_byte_value(data[pos + 1]) << 8)
            let nlen = gfx_byte_value(data[pos + 2]) | (gfx_byte_value(data[pos + 3]) << 8)
            pos += 4
            if (blen ^ 0xFFFF) != nlen {
                err = "zlib: stored block length check failed"
                ok = false
                break
            }
            if pos + blen > dlen {
                err = "zlib: truncated stored block payload"
                ok = false
                break
            }
            if out.len() + blen > expected_len {
                err = "zlib: output exceeds expected size"
                ok = false
                break
            }
            var i = 0
            while i < blen {
                out.push(gfx_byte_value(data[pos + i]))
                i += 1
            }
            pos += blen
        } else if btype == 1 || btype == 2 {
            var lit = GfxHuff { counts: [], symbols: [], maxbits: 0, ok: false }
            var dist = GfxHuff { counts: [], symbols: [], maxbits: 0, ok: false }
            if btype == 1 {
                lit = gfx_huff_fixed_lit()
                dist = gfx_huff_fixed_dist()
            } else {
                // Dynamic Huffman header.
                let h1 = gfx_br_bits(data, pos, bitbuf, bitcnt, 5)
                let h2 = gfx_br_bits(data, h1.pos, h1.buf, h1.cnt, 5)
                let h3 = gfx_br_bits(data, h2.pos, h2.buf, h2.cnt, 4)
                if !h1.ok || !h2.ok || !h3.ok {
                    err = "zlib: truncated dynamic block header"
                    ok = false
                    break
                }
                pos = h3.pos
                bitbuf = h3.buf
                bitcnt = h3.cnt
                let hlit = h1.value + 257
                let hdist = h2.value + 1
                let hclen = h3.value + 4
                if hlit > 286 || hdist > 30 {
                    err = "zlib: invalid dynamic block counts"
                    ok = false
                    break
                }
                let order = [16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15]
                var cl_lengths = filled_array(0, 19)
                var ci = 0
                while ci < hclen {
                    let r = gfx_br_bits(data, pos, bitbuf, bitcnt, 3)
                    if !r.ok {
                        err = "zlib: truncated code-length table"
                        ok = false
                        break
                    }
                    pos = r.pos
                    bitbuf = r.buf
                    bitcnt = r.cnt
                    cl_lengths[order[ci]] = r.value
                    ci += 1
                }
                if !ok {
                    break
                }
                let clh = gfx_huff_build(cl_lengths, 19, 7)
                if !clh.ok {
                    err = "zlib: invalid code-length Huffman table"
                    ok = false
                    break
                }
                let total = hlit + hdist
                var lengths = filled_array(0, total)
                var li = 0
                while li < total {
                    let r = gfx_huff_decode(data, pos, bitbuf, bitcnt, clh)
                    if !r.ok {
                        err = "zlib: invalid code-length symbol"
                        ok = false
                        break
                    }
                    pos = r.pos
                    bitbuf = r.buf
                    bitcnt = r.cnt
                    let sym = r.symbol
                    if sym < 16 {
                        lengths[li] = sym
                        li += 1
                    } else if sym == 16 {
                        if li == 0 {
                            err = "zlib: repeat code with no previous length"
                            ok = false
                            break
                        }
                        let r2 = gfx_br_bits(data, pos, bitbuf, bitcnt, 2)
                        if !r2.ok {
                            err = "zlib: truncated repeat length"
                            ok = false
                            break
                        }
                        pos = r2.pos
                        bitbuf = r2.buf
                        bitcnt = r2.cnt
                        let rep = r2.value + 3
                        if li + rep > total {
                            err = "zlib: code lengths overflow"
                            ok = false
                            break
                        }
                        let prev = lengths[li - 1]
                        var k = 0
                        while k < rep {
                            lengths[li + k] = prev
                            k += 1
                        }
                        li += rep
                    } else if sym == 17 || sym == 18 {
                        let nb = if sym == 17 { 3 } else { 7 }
                        let r2 = gfx_br_bits(data, pos, bitbuf, bitcnt, nb)
                        if !r2.ok {
                            err = "zlib: truncated zero repeat length"
                            ok = false
                            break
                        }
                        pos = r2.pos
                        bitbuf = r2.buf
                        bitcnt = r2.cnt
                        let rep = if sym == 17 { r2.value + 3 } else { r2.value + 11 }
                        if li + rep > total {
                            err = "zlib: code lengths overflow"
                            ok = false
                            break
                        }
                        li += rep
                    } else {
                        err = "zlib: invalid code-length symbol"
                        ok = false
                        break
                    }
                }
                if !ok {
                    break
                }
                if lengths[256] == 0 {
                    err = "zlib: dynamic block has no end-of-block code"
                    ok = false
                    break
                }
                let lit_lengths = lengths.slice(0, hlit)
                let dist_lengths = lengths.slice(hlit, total)
                lit = gfx_huff_build(lit_lengths, hlit, 15)
                dist = gfx_huff_build(dist_lengths, hdist, 15)
                if !lit.ok || !dist.ok {
                    err = "zlib: invalid Huffman table (over-subscribed)"
                    ok = false
                    break
                }
            }
            // Decode literal/length symbols until end-of-block (256).
            var block_done = false
            var block_bad = false
            while !block_done && !block_bad {
                let r = gfx_huff_decode(data, pos, bitbuf, bitcnt, lit)
                if !r.ok {
                    err = "zlib: invalid literal/length code"
                    block_bad = true
                    break
                }
                pos = r.pos
                bitbuf = r.buf
                bitcnt = r.cnt
                let sym = r.symbol
                if sym < 256 {
                    if out.len() >= expected_len {
                        err = "zlib: output exceeds expected size"
                        block_bad = true
                        break
                    }
                    out.push(sym)
                } else if sym == 256 {
                    block_done = true
                } else {
                    let li = sym - 257
                    if li < 0 || li >= 29 {
                        err = "zlib: invalid length code"
                        block_bad = true
                        break
                    }
                    let eb = len_extra[li]
                    var length = len_base[li]
                    if eb > 0 {
                        let r2 = gfx_br_bits(data, pos, bitbuf, bitcnt, eb)
                        if !r2.ok {
                            err = "zlib: truncated length extra bits"
                            block_bad = true
                            break
                        }
                        pos = r2.pos
                        bitbuf = r2.buf
                        bitcnt = r2.cnt
                        length += r2.value
                    }
                    let rd = gfx_huff_decode(data, pos, bitbuf, bitcnt, dist)
                    if !rd.ok {
                        err = "zlib: invalid distance code"
                        block_bad = true
                        break
                    }
                    pos = rd.pos
                    bitbuf = rd.buf
                    bitcnt = rd.cnt
                    let di = rd.symbol
                    if di < 0 || di >= 30 {
                        err = "zlib: invalid distance code"
                        block_bad = true
                        break
                    }
                    let eb2 = dist_extra[di]
                    var distance = dist_base[di]
                    if eb2 > 0 {
                        let r3 = gfx_br_bits(data, pos, bitbuf, bitcnt, eb2)
                        if !r3.ok {
                            err = "zlib: truncated distance extra bits"
                            block_bad = true
                            break
                        }
                        pos = r3.pos
                        bitbuf = r3.buf
                        bitcnt = r3.cnt
                        distance += r3.value
                    }
                    if distance > out.len() {
                        err = "zlib: invalid distance (before start of output)"
                        block_bad = true
                        break
                    }
                    if out.len() + length > expected_len {
                        err = "zlib: output exceeds expected size"
                        block_bad = true
                        break
                    }
                    var k = 0
                    while k < length {
                        let b = out[out.len() - distance]
                        out.push(b)
                        k += 1
                    }
                }
            }
            if block_bad {
                ok = false
                break
            }
        } else {
            err = "zlib: invalid block type 3"
            ok = false
            break
        }
    }
    if !ok {
        return Result::Err(err)
    }
    if out.len() != expected_len {
        return Result::Err("zlib: output size mismatch (got " + str(out.len()) + ", expected " +
            str(expected_len) + ")")
    }
    // Adler-32 trailer (big-endian) follows at the byte boundary.
    if pos + 4 > dlen {
        return Result::Err("zlib: truncated Adler-32 trailer")
    }
    let want = (gfx_byte_value(data[pos]) << 24) | (gfx_byte_value(data[pos + 1]) << 16) |
        (gfx_byte_value(data[pos + 2]) << 8) | gfx_byte_value(data[pos + 3])
    let got = gfx_adler32(out)
    if want != got {
        return Result::Err("zlib: Adler-32 checksum mismatch")
    }
    Result::Ok(out)
}

// Inflate a complete zlib stream (2-byte header, DEFLATE data, Adler-32).
fn gfx_zlib_inflate(zdata: String, expected_len: Int) -> Result<Array<Int>, String> {
    if zdata.len() < 6 {
        return Result::Err("zlib: truncated stream (need at least 6 bytes)")
    }
    let cmf = gfx_byte_value(zdata[0])
    let flg = gfx_byte_value(zdata[1])
    if (cmf & 0x0F) != 8 {
        return Result::Err("zlib: unsupported compression method " + str(cmf & 0x0F) +
            " (deflate required)")
    }
    if (cmf >> 4) > 7 {
        return Result::Err("zlib: invalid window size")
    }
    if ( (cmf * 256) + flg) % 31 != 0 {
        return Result::Err("zlib: invalid header checksum")
    }
    if (flg & 0x20) != 0 {
        return Result::Err("zlib: preset dictionary is not supported")
    }
    gfx_deflate_inflate(zdata, 2, expected_len)
}
