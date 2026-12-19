struct Flags { name: String, bits: Array<Bool> }
struct Box<T> { items: Array<T> }

fn singleton<T>(v: T) -> Array<T> { [v] }

fn append_all<T>(a: Array<T>, b: Array<T>) -> Array<T> {
    var r = a
    for x in b {
        r.push(x)
    }
    r
}

fn pick(i: Int) -> Int { i }

fn first_bit(o: Option<Array<Bool>>) -> Option<Bool> {
    let xs = o?
    Option::Some(xs[0])
}

fn mk_arr() -> Array<Bool> {
    [true, false]
}

fn boundary_sweep() {
    var n = 0
    while n <= 130 {
        var a: Array<Bool> = []
        var i = 0
        while i < n {
            a.push( ( (i * 37 + 11) % 7) < 3)
            i += 1
        }
        var ca = 0
        var sa = 0
        var j = 0
        while j < n {
            if a[j] {
                ca += 1
                sa += j + 1
            }
            j += 1
        }
        var b = a
        if n > 0 {
            b[0] = !b[0]
            b[n - 1] = !b[n - 1]
        }
        var cb = 0
        var sb = 0
        var k = 0
        while k < n {
            if b[k] {
                cb += 1
                sb += k + 1
            }
            k += 1
        }
        let eqb = a == b
        var pop_has = false
        var pop_bit = false
        if n > 0 {
            let po = a.pop()
            pop_has = true
            pop_bit = po.unwrap()
            a.push(pop_bit)
        }
        let mid = n / 2
        let s1 = a.slice(0, n)
        let s2 = a.slice(mid, n)
        let s3 = a.slice(-5, n + 5)
        let s4 = a.slice(n, 0)
        let s60 = a.slice(60, 68)
        let s65 = a.slice(65, 70)
        let eqs = s1 == a
        var r = a
        r.reverse()
        var r2 = r
        r2.reverse()
        let rev = r2 == a
        var c = a
        c.insert(n, true)
        let rm = c.remove(n)
        let ins = c == a && rm
        println("n={} ca={} sa={} cb={} sb={} pop_has={} pop_bit={} eqb={} s1={} s2={} s3={} s4={} s60={} s65={} eqs={} rev={} ins={}",
            n, ca, sa, cb, sb, pop_has, pop_bit, eqb, s1.len(), s2.len(), s3.len(), s4.len(), s60, s65, eqs, rev, ins)
        n += 1
    }
    var g: Array<Bool> = []
    var gi = 0
    while gi < 75 {
        g.push( ( (gi * 37 + 11) % 7) < 3)
        gi += 1
    }
    let orig = g
    var pops: Array<Bool> = []
    var pi = 0
    while pi < 12 {
        let p = g.pop()
        pops.push(p.unwrap())
        pi += 1
    }
    var ri = pops.len() - 1
    while ri >= 0 {
        g.push(pops[ri])
        ri -= 1
    }
    var sum = 0
    var si = 0
    while si < g.len() {
        if g[si] { sum += si + 1 }
        si += 1
    }
    println("boundary pops={} len={} restored={} sum={}", pops, g.len(), g == orig, sum)
    var m: Map<String, Bool> = Map {}
    var mi = 0
    while mi < 100 {
        m[format("k{}", mi)] = ( (mi * 37 + 11) % 7) < 3
        mi += 1
    }
    let vals = m.values()
    var count = 0
    var vi = 0
    while vi < vals.len() {
        if vals[vi] { count += 1 }
        vi += 1
    }
    var exp: Array<Bool> = []
    var ei = 0
    while ei < 100 {
        exp.push( ( (ei * 37 + 11) % 7) < 3)
        ei += 1
    }
    println("map_values100 len={} count={} eq={} any={} all={}", vals.len(), count,
        vals == exp, vals.any(|b| b), vals.all(|b| b))
}

fn main() {
    let sg = singleton(true)
    let sg2 = singleton(false)
    println("sg={} {} {}", sg, sg2, len(sg))
    var ap = append_all( [true], [false, true])
    ap.push(false)
    println("ap={}", ap)

    var s = Flags { name: "x", bits: [true, false] }
    s.bits = [false]
    s.bits.push(true)
    println("s={}", s)

    var m: Map<String, Array<Bool>> = Map { "a": [true] }
    var mv = m["a"]
    mv.push(false)
    println("m_a={} mv={}", m["a"], mv)
    let got = m.get("a")
    println("got={} missing={}", got, m.get("z"))
    var gotv = got.unwrap()
    gotv[0] = false
    println("m_a={} gotv={}", m["a"], gotv)

    var sl = m["a"].slice(0, 1)
    sl[0] = false
    println("m_a={} sl={}", m["a"], sl)

    var grid: Array<Array<Bool>> = []
    var row = [true]
    grid.push(row)
    row[0] = false
    println("grid={} row={}", grid, row)

    var v: Array<Bool> = []
    println("empty pop={} first={} last={}", v.pop(), v.first(), v.last())
    v.push(true)
    v.clear()
    v.push(false)
    println("after clear push={} cap? len={}", v, v.len())

    let os: Option<Array<Bool>> = Option::Some( [true, false])
    println("osmap={} andthen={}", os.map(|xs| xs), os.and_then(|xs| Option::Some(xs.len())))
    let os2 = os.map(|xs| xs)
    var osu = os2.unwrap()
    osu[0] = false
    println("os={} os2={} osu={}", os, os2, osu)

    var st = FlagState::Set( [true, false])
    match st {
        FlagState::Set(bits) => println("matched={}", bits),
        FlagState::Unset => println("unset"),
    }

    let nested: Array<Array<Bool>> = [ [true], []]
    println("nested_eq={} to_str={} fmt={}", nested == [ [true], []], str(nested), format("{}", [true]))
    println("map_bool_keys={}", Map { true: 1, false: 2 }.keys().len())
    var mb: Map<Bool, Int> = Map { true: 1, false: 2 }
    let k = mb.keys()
    println("klen={} sum={}", k.len(), k.reduce(0, |acc, b| if b { acc + 1 } else { acc }))

    var full = [true, false, true, false]
    full.insert(1, true)
    full.insert(5, false)
    full.remove(0)
    println("full={}", full)
    var lit = [true, false]
    println("litpop={} lit={}", lit.pop(), lit)
    var mb2: Map<Bool, Bool> = Map {}
    mb2[true] = false
    mb2[false] = true
    println("mb2_len={} {} {}", mb2.len(), mb2[true], mb2[false])
    var seq = [true, false, true, true, false]
    var br = 0
    for b in seq {
        if !b { continue }
        br += 1
        if br == 2 { break }
    }
    println("loop br={}", br)
    let rok: Result<Bool, String> = Result::Ok(true)
    let rmap = rok.map(|b|[b,!b])
    let rerr: Result<Bool, String> = Result::Err("e")
    let rmap2 = rerr.map(|b|[b])
    println("rmap={} rmap2={}", rmap, rmap2)
    println("nested2={}", [ [true], [false, true]] == [ [true], [false, true]])
    println("bool_eq={} {}", Map { "t": true } == Map { "t": true }, Map { "t": true } == Map { "t": false })

    var mcopy = m
    mcopy["a"].push(false)
    println("m_a={} mcopy_a={}", m["a"], mcopy["a"])
    let mba: Map<Bool, Array<Bool>> = Map { true: [true, false] }
    let mba_vals = mba.values()
    println("mba={} mba_val={} vals_len={} vals0={}", mba, mba[true], mba_vals.len(), mba_vals[0])
    println("first_bit={} {}", first_bit(Option::Some( [true, false])), first_bit(Option::None))
    let from_int = [1, 2, 3].map(|x| x > 1)
    let from_str = ["a", "bb", "ccc"].map(|s| s.len() > 1)
    println("from_int={} from_str={}", from_int, from_str)
    var seq2 = [true, false, true]
    println("pick={} first0={}", seq2[pick(2)], mk_arr()[0])
    let u = (seq2[0] = false)
    let flag = true
    seq2[1] = flag
    println("assign_unit={} seq2={}", u, seq2)
    println("map_index_assign={}", mba_vals[0].len())
    boundary_sweep()
}

enum FlagState {
    Set(Array<Bool>),
    Unset,
}
