// Iterator<T> protocol edge cases beyond the corpus fixtures: snapshots and
// value semantics across every owning boundary (arrays, Maps, structs,
// Option/Result, closures, generics), adapter composition, range extremes,
// String byte iteration, aggregate elements and for-loop control flow.
struct Holder { it: Iterator<Int>, label: String }
struct ItBox<T> { it: Iterator<T> }
struct PairBox<A, B> { a: Iterator<A>, b: Iterator<B> }
struct Wrap { v: Int }
enum Slot { One(Iterator<Int>), Two(String, Iterator<String>) }

fn wrap<T>(x: Array<T>) -> Iterator<T> { x.iter() }
fn isolate<T>(b: ItBox<T>) -> Iterator<T> { b.it }
fn first_of(it: Iterator<Int>) -> Option<Int> {
    for x in it {
        return Option::Some(x)
    }
    Option::None
}
fn sum_res(it: Iterator<Result<Int, String>>) -> Result<Int, String> {
    var total = 0
    for r in it {
        total = total + r?
    }
    Result::Ok(total)
}
fn take_some(it: Iterator<Int>, n: Int) -> Array<Int> {
    var out: Array<Int> = []
    for x in it {
        if x < 0 { continue }
        if out.len() == n { break }
        out.push(x)
    }
    out
}
fn make_holder(start: Int) -> Holder {
    var it = (start..start + 4).iter()
    let first = it.next().unwrap()
    Holder { it: it, label: str(first) }
}
fn chain3<T>(a: Iterator<T>, b: Iterator<T>, c: Iterator<T>) -> Iterator<T> { a.chain(b).chain(c) }
fn drain_map_value(m: Map<String, Iterator<Int>>) -> Array<Int> { m["k"].collect() }

fn sec_snapshots() {
    var arr = [1, 2, 3]
    let ait = arr.iter()
    arr.push(99)
    arr[0] = 42
    println("arr snap {} now {}", ait.collect(), arr)

    var mm = Map { "a": 1, "b": 2, "c": 3 }
    let kit = mm.keys_iter()
    let vit = mm.values_iter()
    let pit = mm.iter()
    let mit = mm.iter().map(|p| p.first)
    mm.remove("b")
    mm.insert("d", 4)
    println("map snap keys {} vals {} pairs {} mapped {}", kit.collect(), vit.collect(), pit.map(|p| p.first).collect(), mit.collect())

    var h = Holder { it: [1, 2].iter(), label: "h" }
    var hc = h
    hc.it.next()
    println("holder {} {} {}", h.it.collect(), hc.it.collect(), hc.label)

    var box: ItBox<Int> = ItBox { it: [1, 2, 3].iter() }
    var box2 = box
    println("itbox {} {} {}", box.it.next().unwrap(), box2.it.next().unwrap(), box2.it.collect())
    println("isolate {} {}", isolate(box).collect(), box.it.collect())
    var pbox: PairBox<Int, String> = PairBox { a: [1].iter(), b: ["x"].iter() }
    println("pairbox {} {}", pbox.a.collect(), pbox.b.collect())
    println("wrap {} {}", wrap( [1, 2]).collect(), wrap( ["a", "b"]).collect())

    var holders: Array<Iterator<Int>> = [ [1, 2].iter(), [3, 4].iter()]
    var holders_copy = holders
    println("holders {} {} {}", holders[0].next().unwrap(), holders[1].next().unwrap(), holders_copy[0].next().unwrap())
    holders[0] = [9].iter()
    println("holders2 {} {}", holders[0].next().unwrap(), holders_copy[0].collect())

    let opt: Option<Iterator<Int>> = Option::Some( (10..13).iter())
    let opt_copy = opt
    match opt_copy {
        Option::Some(v) => {
            var c = v
            println("opt {} {}", c.next().unwrap(), v.collect())
        },
        Option::None => println("opt none"),
    }
    let res: Result<Iterator<Int>, String> = Result::Ok( (20..22).iter())
    match res {
        Result::Ok(v) => println("res {}", v.map(|x| x * 2).collect()),
        Result::Err(e) => println("err {}", e),
    }
    let slot = Slot::One( [5, 6].iter())
    match slot {
        Slot::One(it) => println("slot {}", it.collect()),
        Slot::Two(s, it) => println("slot2 {} {}", s, it.collect()),
    }
    let slot2 = Slot::Two("x", ["p", "q"].iter())
    match slot2 {
        Slot::One(it) => println("slot {}", it.collect()),
        Slot::Two(s, it) => println("slot2 {} {}", s, it.collect()),
    }

    var mapit = Map { "k": [1, 2, 3].iter() }
    println("mapval {} {} {}", mapit["k"].next().unwrap(), mapit["k"].collect(), drain_map_value(mapit))
    mapit.insert("k", [5].iter())
    println("mapval2 {}", mapit["k"].collect())

    var a = [1, 2].iter()
    var b = a
    println("copy {} {} {}", a.next().unwrap(), b.next().unwrap(), b.collect())
    var ai = [7, 8].iter().into_iter()
    println("intoiter {} {}", ai.next().unwrap(), ai.collect())
}

fn sec_adapters() {
    let emp: Array<Int> = []
    println("take0 {} take_neg {}", [1, 2, 3].iter().take(0).collect(), [1, 2, 3].iter().take(0 - 2).collect())
    println("skip_neg {} skip_big {}", [1, 2, 3].iter().skip(0 - 2).collect(), [1, 2, 3].iter().skip(9).collect())
    println("take_big {} take_skip {}", [1, 2].iter().take(9).collect(), [1, 2].iter().take(1).skip(2).collect())
    println("zip {}", [1, 2, 3].iter().zip( [10, 20].iter()).map(|p| p.first * 100 + p.second).collect())
    println("zip2 {}", [1].iter().zip( [10, 20, 30].iter()).map(|p| p.first * 100 + p.second).collect())
    println("zip3 {} {} {}", emp.iter().zip( [1, 2].iter()).count(), [1, 2].iter().zip(emp.iter()).count(), emp.iter().zip(emp.iter()).count())
    println("rev empty {} one {} chain {}", emp.iter().rev().collect(), [7].iter().rev().collect(), (0..3).iter().chain( [3, 4].iter()).rev().collect())
    println("rev string {} filter {} revrev {}", "abc".iter().rev().collect(), [1, 2, 3, 4].iter().filter(|x| x % 2 == 0).rev().collect(), [1, 2, 3].iter().rev().rev().collect())
    println("filter_map {}", [1, 2, 3, 4].iter().filter_map(|x| if x % 2 == 0 { Option::Some(x * 10) } else { Option::None }).collect())
    println("enum_after_filter {}", [1, 2, 3, 4].iter().filter(|x| x % 2 == 1).enumerate().map(|e| str(e.index) + ":" + str(e.value)).collect())
    println("zip_enum {}", [1, 2].iter().enumerate().zip( [9, 8].iter()).map(|p| str(p.first.index) + ":" + str(p.first.value) + ":" + str(p.second)).collect())
    println("chain3 {}", chain3( [1].iter(), [2, 3].iter(), [4].iter()).collect())
    println("skip_take_take {}", (0..10).iter().skip(3).take(4).take(2).collect())
    println("chain_string {}", "ab".iter().chain( ["c", "d"].iter()).collect())
    println("map_chain {}", [1, 2].iter().map(|x| x * 3).chain( [7].iter()).filter(|x| x > 3).collect())
}

fn sec_consumers() {
    var it = [10, 20, 30].iter()
    println("nth {} {} {} {}", it.nth(1).unwrap(), it.nth(0).unwrap(), it.nth(5).is_none(), it.nth(0 - 1).is_none())
    println("after nth {}", it.next().unwrap())
    let emp: Array<Int> = []
    println("empty {} {} {} {} {} {}", emp.iter().last().is_none(), emp.iter().nth(0).is_none(), emp.iter().find(|x| x > 0).is_none(), emp.iter().any(|x| x > 0), emp.iter().all(|x| x > 0), emp.iter().count())
    println("last {} {}", [1, 2, 3].iter().last().unwrap(), [1, 2, 3].iter().find(|x| x % 2 == 0).unwrap())
    println("fold {} reduce {} {}", [1, 2, 3, 4].iter().fold(0, |a, x| a + x), [1, 2, 3, 4].iter().reduce(1, |a, x| a * x), [1, 2, 3, 4].iter().skip(1).take(3).fold(0, |a, x| a * 10 + x))
    println("fold_empty {} {}", emp.iter().fold(42, |a, x| a + x), emp.iter().reduce(7, |a, x| a * x))
    println("fold_str {}", ["a", "b", "c"].iter().fold("", |a, s| a + s))
    println("fold_agg {}", [1, 2, 3].iter().fold("", |a, x| a + "[" + str(x) + "]"))
    var ex = [1].iter()
    println("nexts {} {} {} {}", ex.next().unwrap(), ex.next().is_none(), ex.next().is_none(), ex.count())
    var seq = (0..5).iter()
    let s = seq.enumerate().map(|e| e.index + e.value)
    println("seq {} {} {}", s.last().unwrap(), s.nth(2).unwrap(), s.collect())
}

fn sec_range() {
    let max = 9223372036854775807
    let min = 0 - 9223372036854775807 - 1
    println("range incl max {} excl {}", (max..=max).iter().collect(), (max..max).iter().count())
    println("range pair {}", ( (max - 2)..=max).iter().collect())
    println("range neg {} {} {}", (0 - 3..=0 - 1).iter().collect(), (0 - 3..0 - 1).iter().collect(), (0 - 1..0 - 3).iter().count())
    println("range min {}", (min..= (min + 1)).iter().collect())
    println("range rev {}", (min..= (min + 2)).iter().rev().collect())
    println("range skip_take {}", (0..10).iter().skip(2).take(3).map(|x| x * x).collect())
    println("range chain {}", (0..2).iter().chain( (5..7).iter()).enumerate().map(|e| e.value - e.index).collect())
}

fn sec_strings() {
    println("utf8 len {} count {}", "hé".len(), "hé".iter().count())
    println("utf8 bytes {}", "hé".iter().map(|c| c.len()).collect())
    println("bytes {}", "abc".iter().map(|c| c + c).collect())
    println("skip_take {} rev {}", "abcdef".iter().skip(2).take(3).collect(), "xyz".iter().rev().map(|c| c.to_upper()).collect())
    println("chain_rev {}", "ab".iter().chain("cd".iter()).rev().collect())
    println("enum_chars {}", "hi".iter().enumerate().map(|e| str(e.index) + "=" + e.value).collect())
    println("for_chars {}", "héllo".iter().count())
}

fn sec_elements() {
    let fs = [1.5, 2.5, 3.5, 4.5]
    println("fmap {}", fs.iter().map(|x| x * 2.0).collect())
    println("ffilt {}", fs.iter().filter(|x| x > 2.5).collect())
    println("fmapfilt {}", fs.iter().map(|x| x * 2.0).filter(|x| x > 6.0).collect())
    println("ffmap {}", fs.iter().filter_map(|x| if x > 2.5 { Option::Some(x + 0.5) } else { Option::None }).collect())
    println("fzip {}", fs.iter().zip( [10, 20, 30].iter()).map(|p| p.first + float(p.second)).collect())
    println("fenum {}", fs.iter().enumerate().map(|e| e.value + float(e.index)).collect())
    println("frev {} fchain {}", fs.iter().rev().collect(), [1.0].iter().chain(fs.iter()).collect())
    println("fcons {} {} {} {} {}", fs.iter().find(|x| x > 3.0).unwrap(), fs.iter().any(|x| x > 4.0), fs.iter().all(|x| x > 1.0), fs.iter().nth(2).unwrap(), fs.iter().fold(0.0, |a, x| a + x))
    let bs = [true, false, true, false]
    println("bmap {} bfilt {}", bs.iter().map(|b| !b).collect(), bs.iter().filter(|b| b).collect())
    println("bcons {} {} {} {} {}", bs.iter().count(), bs.iter().any(|b| b), bs.iter().all(|b| b), bs.iter().rev().collect(), bs.iter().zip( [1, 2].iter()).map(|p| p.second).collect())
    let ss = ["alpha", "b", "", "delta"]
    println("smap {} sfilt {}", ss.iter().map(|s| s.len()).collect(), ss.iter().filter(|s| s.len() > 1).collect())
    println("sfmap {} senum {}", ss.iter().filter_map(|s| if s.len() > 0 { Option::Some(s + "!") } else { Option::None }).collect(), ss.iter().enumerate().map(|e| str(e.index) + ":" + e.value).collect())
    println("scons {} {} {} {}", ss.iter().last().unwrap(), ss.iter().nth(1).unwrap(), ss.iter().find(|s| s.starts_with("d")).unwrap(), ss.iter().fold("", |a, s| a + "[" + s + "]"))
    println("schain {}", ss.iter().chain( ["e", "f"].iter()).rev().take(2).collect())

    let ws = [Wrap { v: 1 }, Wrap { v: 2 }, Wrap { v: 3 }]
    println("wmap {}", ws.iter().map(|w| w.v * 10).collect())
    println("wfmap {}", ws.iter().filter_map(|w| if w.v % 2 == 1 { Option::Some(Wrap { v: w.v + 1 }) } else { Option::None }).map(|w| w.v).collect())
    let nested_arrays = [ [1, 2], [3], [4, 5, 6]]
    var rev_arrays = nested_arrays.iter().rev().collect()
    rev_arrays[0].push(9)
    println("rev arrays {} {}", nested_arrays, rev_arrays)
    let it_of_it = [ [1, 2], [3, 4]].iter().map(|a| a.iter())
    let collected = it_of_it.collect()
    println("itofit {} {}", collected[0].collect(), collected[1].collect())
    var c0 = collected[0]
    println("itofit2 {} {}", c0.next().unwrap(), c0.collect())
}

fn sec_loops() {
    let emp: Array<Int> = []
    var sum = 0
    for p in [1, 2, 3].iter().rev().enumerate() {
        sum = sum + p.index * 10 + p.value
    }
    println("for rev enum {}", sum)
    var str = ""
    for c in "abcd".iter().skip(1).take(2) {
        str = str + c
    }
    println("for str {}", str)
    var zp = 0
    for p in (0..5).iter().zip( ["a", "b", "c"].iter()) {
        zp = zp + p.first
    }
    println("for zip {}", zp)
    println("take_some {} {}", take_some( [0 - 1, 2, 0 - 3, 4, 5, 6].iter(), 2), take_some( [1].iter(), 0))
    println("first_of {} {}", first_of( [9, 8].iter()).unwrap(), first_of(emp.iter()).is_none())
    let roks: Array<Result<Int, String>> = [Result::Ok(1), Result::Ok(2)]
    let rbad: Array<Result<Int, String>> = [Result::Ok(1), Result::Err("bad")]
    let remp: Array<Result<Int, String>> = []
    println("sum_res {} {} {}", sum_res(roks.iter()).unwrap(), sum_res(rbad.iter()).is_err(), sum_res(remp.iter()).unwrap())

    var h = make_holder(4)
    var loop_sum = 0
    for x in h.it {
        loop_sum = loop_sum + x
    }
    println("holder {} {} {}", h.label, loop_sum, h.it.next().unwrap())

    var mm = Map { "k": [1, 2, 3].iter() }
    var ms = 0
    for x in mm["k"] {
        ms = ms + x
    }
    println("for mapval {} {}", ms, mm["k"].collect())

    var it = (0..5).iter()
    var total = 0
    while let Option::Some(v) = it.next() {
        total = total + v
    }
    println("while let {} {}", total, it.next().is_none())

    var n = 0
    for i in (0..3).iter() {
        for j in [1, 2].iter() {
            if j == 2 { continue }
            for k in (0..2).iter() {
                n = n + i * 100 + j * 10 + k
            }
        }
    }
    println("nested {}", n)
}

fn sec_closures() {
    var cap_src = [1, 2, 3].iter()
    let captured = || cap_src.collect()
    println("cap first {} now {}", captured(), cap_src.next().unwrap())
    println("cap again {}", captured())
    let make = || [7, 8].iter()
    var made = make()
    println("made {} {}", made.next().unwrap(), made.collect())
    let mk = |n: Int|(0..n).iter().map(|x| x * 10)
    var mk1 = mk(3)
    println("mk {} {}", mk1.next().unwrap(), mk1.collect())
    let useit = |it: Iterator<Int>| it.fold(0, |a, x| a + x)
    println("useit {} {}", useit( [1, 2, 3].iter()), useit( [4, 5].iter().map(|x| x * 2)))
    let bump = |x: Int| x + 1
    var it1 = [1, 2].iter().map(bump)
    var it2 = it1
    println("bump {} {} {}", it1.next().unwrap(), it2.next().unwrap(), it1.collect())
}

fn main() {
    sec_snapshots()
    sec_adapters()
    sec_consumers()
    sec_range()
    sec_strings()
    sec_elements()
    sec_loops()
    sec_closures()
}
