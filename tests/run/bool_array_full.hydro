struct Flags {
    name: String,
    bits: Array<Bool>,
}

struct Box<T> {
    items: Array<T>,
}

impl <T> Box<T> {
    fn len(self) -> Int { self.items.len() }

    fn add(self, v: T) -> Box<T> {
        var copy = self.items
        copy.push(v)
        Box { items: copy }
    }
}

enum FlagState {
    Set(Array<Bool>),
    Unset,
}

trait Describe {
    fn describe(self) -> String
}

impl Describe for Flags {
    fn describe(self) -> String {
        format("Flags({}, {})", self.name, self.bits)
    }
}

impl Describe for Box<Bool> {
    fn describe(self) -> String {
        format("Box({})", self.items)
    }
}

trait Bit {
    fn as_int(self) -> Int
    fn flip(self) -> Bool
}

impl Bit for Bool {
    fn as_int(self) -> Int {
        if self { 1 } else { 0 }
    }

    fn flip(self) -> Bool {
        !self
    }
}

fn ident<T>(a: Array<T>) -> Array<T> { a }

fn make_filled<T>(v: T, n: Int) -> Array<T> { filled_array(v, n) }

fn all_of<T>(a: Array<T>, pred: fn (T) -> Bool) -> Bool { a.all(pred) }

fn idx_of(i: Int) -> Int { i }

fn toggle_val(b: Bool) -> Bool {!b }

fn bit_val(b: Bool) -> Int {
    if b { 1 } else { 0 }
}

fn mutate_bool_arr(x: Array<Bool>) -> Array<Bool> {
    var y = x
    y[0] = false
    y.push(true)
    y
}

fn ret_bool_arr() -> Array<Bool> {
    var r = [true, false]
    r.push(true)
    r
}

fn section_0() {
    var a = [true, false, true, true]
    println("a={} len={} idx={} str={} fmt={}", a, a.len(), a[2], str(a), format("{}", a))

    a[0] = false
    a[idx_of(1)] = true
    a[2] = toggle_val(a[2])
    a[idx_of(3)] = toggle_val(a[0])
    a[1] = !a[idx_of(0)]
    println("a2={}", a)

    var on = 0
    for b in a {
        if b { on += 1 }
    }
    var wi = 0
    var wsum = 0
    while wi < a.len() {
        if a[wi] { wsum += 1 }
        wi += 1
    }
    println("on={} wsum={}", on, wsum)

}

fn section_3() {
    var v: Array<Bool> = []
    let empt: Array<Bool> = []
    println("empty={} is_empty={} len={}", v, v.is_empty(), v.len())
    v.push(true)
    v.push(false)
    var k = 0
    while k < 10 {
        v.push(k % 2 == 0)
        k += 1
    }
    println("v={} len={}", v, v.len())
    let p1 = v.pop()
    let p2 = v.pop()
    let p3 = v.pop()
    println("pops={} {} {} rest={}", p1, p2, p3, v)
    v.insert(0, true)
    v.insert(v.len(), false)
    v.insert(2, true)
    let removed = v.remove(2)
    println("rem={} v={}", removed, v)
    v.reverse()
    println("rev={}", v)
    println("contains={} {} {}", v.contains(true), v.contains(false), empt.contains(true))
    let sl = v.slice(1, 4)
    let sl2 = v.slice(-5, 100)
    let sl3 = v.slice(4, 2)
    println("slices={} {} {} {}", empt.slice(0, 0), sl, sl2, sl3)
    println("first_last={} {} {} {}", v.first(), v.last(), empt.first(), empt.last())
    v.clear()
    println("cleared={} len={} is_empty={}", v, v.len(), v.is_empty())

}

fn section_4() {
    let f = filled_array(true, 5)
    let f2 = filled_array(false, 3)
    let f3 = make_filled(true, 4)
    let f4: Array<Bool> = filled_array(false, 0)
    println("filled={} {} {} {}", f, f2, f3, f4)

}

fn section_5() {
    var orig = [true, true]
    var copy = orig
    copy[0] = false
    println("orig={} copy={}", orig, copy)
    var mutated = mutate_bool_arr(orig)
    println("after_mutate orig={} mutated={}", orig, mutated)
    var ret = ret_bool_arr()
    ret[0] = false
    println("ret={}", ret)
    var assigned = [false]
    assigned = orig
    assigned[1] = false
    println("assigned={} orig={}", assigned, orig)

}

fn section_6() {
    var cap = [true, false]
    let cfn = |i: Int| cap[i]
    cap[0] = false
    let mk = |n: Int| filled_array(true, n)
    let capmap = |xs: Array<Bool>| xs.map(|b| !b)
    println("closure cap={} cfn0={} mk={} capmap={}", cap, cfn(0), mk(3), capmap( [true, false]))

}

fn section_7() {
    let base = [true, false, true, false, true]
    let empt: Array<Bool> = []
    let inv = base.map(|b| !b)
    let mapped_int = base.map(|b| bit_val(b))
    let filtered = base.filter(|b| b)
    let sum = base.reduce(0, |acc, b| acc + bit_val(b))
    let red_bool = base.reduce(true, |acc, b| acc && b)
    let mapped_bools = base.map(|b| b && true)
    let nested_map = base.map(|b|[b,!b])
    println("inv={} mapped_int={} filtered={}", inv, mapped_int, filtered)
    println("sum={} red_bool={} mapped_bools={} nested_map={}", sum, red_bool, mapped_bools, nested_map)
    println("any={} all={} any_false={} all_empty={}",
        base.any(|b| b), base.all(|b| b), base.any(|b| !b), empt.all(|b| b))
    let all_true = [true, true, true]
    println("all_true={} find={} find_none={}", all_true.all(|b| b), base.find(|b| !b), all_true.find(|b| !b))

}

fn section_8() {
    let empt: Array<Bool> = []
    println("eq={} {} {} {} {}", [true, false] == [true, false], [true] != [true, false],
        empt == [], [true, false] == [false, true], [true] == [true, true])

}

fn section_9() {
    let s1 = Flags { name: "a", bits: [true, false] }
    let s2 = Flags { name: "a", bits: [true, false] }
    var s3 = s1
    s3.bits[0] = false
    s3.bits.push(true)
    println("s1={} s2={} s3={}", s1, s2, s3)
    println("s_eq={} {} desc={}", s1 == s2, s1 != s3, s1.describe())
    var fl = Flags { name: "field", bits: [true] }
    fl.bits.push(false)
    fl.bits.insert(0, true)
    let fpop = fl.bits.pop()
    println("field={} pop={}", fl.bits, fpop)

}

fn section_10() {
    var grid: Array<Array<Bool>> = [ [true, false], [false], []]
    grid[0][1] = true
    grid[1].push(true)
    grid.push( [true, true, true])
    println("grid={} len={} g01={}", grid, grid.len(), grid[0][1])
    var gcopy = grid
    grid[0][0] = false
    println("grid={}", grid)
    println("gcopy={} geq={}", gcopy, grid == gcopy)
    let g3 = gcopy.map(|row| row.filter(|b| b))
    println("g3={} glast={} gfirst={} gslice={}", g3, gcopy.last(), gcopy.first(), gcopy.slice(1, 3))
    for row in g3 {
        print("{} ", row.len())
    }
    println()

}

fn section_11() {
    var m: Map<String, Array<Bool>> = Map { "a": [true, false] }
    m["a"].push(true)
    m["b"] = [false]
    let m_expected: Map<String, Array<Bool>> = Map { "a": [true, false, true], "b": [false] }
    println("m_a={} m_b={} meq={} mlen={} mkeys_len={} mkeys_has={}", m["a"], m["b"], m == m_expected, m.len(), m.keys().len(), m.keys().contains("a") && m.keys().contains("b"))
    var m1: Map<String, Array<Bool>> = Map { "only": [true] }
    println("m1={}", m1)

}

fn section_12() {
    let mbool: Map<String, Bool> = Map { "lo": false, "hi": true }
    let vals = mbool.values()
    println("vals_len={} any={} all={} count={}", vals.len(), vals.any(|b| b), vals.all(|b| b),
        vals.reduce(0, |acc, b| acc + bit_val(b)))
    let mone: Map<String, Bool> = Map { "k": true }
    println("mone={} get={}", mone, mbool["lo"])

}

fn section_13() {
    let bm: Map<Bool, String> = Map { true: "yes", false: "no" }
    let bk = bm.keys()
    println("bk_len={} has_t={} has_f={} get_t={} get_f={}", bk.len(), bk.contains(true),
        bk.contains(false), bm[true], bm[false])
    let bb: Map<Bool, Bool> = Map { true: false, false: true }
    let bv = bb.values()
    println("bv_len={} any={} all={} count={}", bv.len(), bv.any(|x| x), bv.all(|x| x),
        bv.reduce(0, |acc, x| acc + bit_val(x)))
    println("bt_one={} bb_eq={}", Map { true: false }, bb == Map { true: false, false: true })

}

fn section_14() {
    let base = [true, false, true, false, true]
    let os: Option<Array<Bool>> = Option::Some( [true, false])
    let onone: Option<Array<Bool>> = Option::None
    println("os={} on={} eq={} {}", os, onone, os == Option::Some( [true, false]), os != onone)
    var oa = os.unwrap()
    oa[0] = false
    println("os={} oa={}", os, oa)
    println("osmap={} known={} def={}", os.map(|xs| xs.len()), Option::Some( [true]).is_some(), onone.unwrap_or( [false, true]))
    let ob: Option<Bool> = base.find(|b| !b)
    println("ob={} unwrap={} eq={}", ob, ob.unwrap(), ob == Option::Some(false))
    let rr: Result<Array<Bool>, String> = Result::Ok( [true, true])
    let re: Result<Array<Bool>, String> = Result::Err("nope")
    println("rr={} re={}", rr, re)
    println("rr_eq={} {}", rr == Result::Ok( [true, true]), rr.is_ok())

}

fn section_15() {
    let st = FlagState::Set( [true, false, true])
    let un = FlagState::Unset
    println("state={} {} {}", st, un, st == FlagState::Set( [true, false, true]))

}

fn section_16() {
    var ga = [true]
    var gb = ident(ga)
    gb.push(false)
    println("ga={} gb={}", ga, gb)
    let bf = Box { items: [true, false] }
    println("box={} len={} add={}", bf.items, bf.len(), bf.add(true).items)
    let bf2: Box<Bool> = bf.add(false)
    println("box2={} {}", bf2.items, bf2.len())
    println("all_of={} {} make_filled={}", all_of( [true, true], |b| b), all_of( [true, false], |b| b), make_filled(false, 2))

}

fn section_17() {
    println("bit={} {} {} {}", true.as_int(), false.as_int(), true.flip(), false.flip())
    let t = [true, false, false]
    println("tdescribe={} boxdesc={}", Flags { name: "tr", bits: t }.describe(),
        Box { items: [true, false] }.describe())

}

fn section_18() {
    let mixed = Flags { name: "fmt", bits: [false, true] }
    println("mixed={} nested={}", mixed, [Flags { name: "x", bits: [true] }])
    println("fmt_args={}", format("{} {} {}", [true, false], Option::Some( [false]), Map { "z": [true] }))
}

fn main() -> Int {
    section_0()
    section_3()
    section_4()
    section_5()
    section_6()
    section_7()
    section_8()
    section_9()
    section_10()
    section_11()
    section_12()
    section_13()
    section_14()
    section_15()
    section_16()
    section_17()
    section_18()
    0
}
