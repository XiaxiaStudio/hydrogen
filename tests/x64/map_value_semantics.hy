struct P {
    x: Int,
    y: Array<Int>,
}

enum E {
    A(Int),
    B(Map<String, Int>),
    C(Array<Int>),
}

struct Holder {
    m: Map<String, Int>,
    name: String,
}

fn noop() {}

fn take_map(m: Map<String, Int>) -> Map<String, Int> {
    var c = m
    c.insert("t", 100)
    c
}

fn make_map() -> Map<String, Array<Int>> {
    Map { "p": [1, 2], "q": [3] }
}

const CM: Map<String, Int> = Map { "x": 1, "y": 2 }
const CA: Map<String, Array<Int>> = Map { "a": [1, 2] }

fn main() -> Int {
    // Copying a map deep-clones aggregate values; the source is unaffected.
    var m: Map<String, Array<Int>> = Map { "a": [1, 2], "b": [3] }
    var m2 = m
    m2["a"].push(9)
    m2["b"] = [7, 8]
    m2.insert("c", [5])
    println("m={} m2={}", m, m2)
    // get() returns a deep copy of the value on Some.
    let got = m.get("a")
    var gv = got.unwrap()
    gv.push(100)
    println("m_get={} got={} gv={}", m, got, gv)
    // remove() transfers ownership of the removed value (no extra clone).
    let removed = m.remove("b")
    var rv = removed.unwrap()
    rv.push(55)
    println("m_rem={} removed={} rv={}", m, removed, rv)
    // values() returns an independent array of cloned values.
    let vals = m.values()
    var v0 = vals[0]
    v0.push(77)
    println("m_vals={} vals={} v0={}", m, vals, v0)
    // Nested maps clone recursively.
    var nm = Map { "k": Map { "x": 1, "y": 2 } }
    var n2 = nm
    n2["k"]["x"] = 5
    n2["k"].insert("z", 3)
    println("nm={} n2={} eq={}", nm, n2, nm == Map { "k": Map { "x": 1, "y": 2 } })
    let ng = nm.get("k")
    var ngm = ng.unwrap()
    ngm["x"] = 42
    println("nm_get={} ng={}", nm, ng)
    let nr = nm.remove("k")
    var nrm = nr.unwrap()
    nrm["x"] = 99
    println("nm_rem={} nr={} nrm={}", nm, nr, nrm)
    // Struct values in a map.
    var pm = Map { "p": P { x: 1, y: [1, 2] } }
    var pc = pm
    pc["p"].x = 9
    pc["p"].y.push(3)
    let pg = pm.get("p")
    var pgv = pg.unwrap()
    pgv.x = 50
    pgv.y.push(99)
    println("pm={} pc={} pg={} pgv={}", pm, pc, pg, pgv)
    // Maps in arrays and structs.
    var arr: Array<Map<String, Int>> = [Map { "a": 1 }, Map { "a": 2 }]
    var arr2 = arr
    arr2[0]["a"] = 10
    arr2[0].insert("b", 11)
    println("arr={} arr2={}", arr, arr2)
    var hp = Holder { m: Map { "h": 1 }, name: "h" }
    var hp2 = hp
    hp2.m["h"] = 2
    hp2.m.insert("i", 3)
    println("hp={} hp2={}", hp, hp2)
    // Maps in enums, Option and Result.
    var en: E = E::B(Map { "e": 1 })
    match en {
        E::B(mm) => println("en_b={}", mm),
        E::A(n) => println("en_a={}", n),
        E::C(a) => println("en_c={}", a),
    }
    println("en_eq={} en_ne={}", en == E::B(Map { "e": 1 }), en != E::B(Map { "e": 2 }))
    var opt: Option<Map<String, Int>> = Option::Some(Map { "o": 1 })
    println("opt={} {} {}", opt, opt == Option::Some(Map { "o": 1 }), opt.unwrap().get("o"))
    var res: Result<Map<String, Int>, String> = Result::Ok(Map { "r": 1 })
    println("res={} eq={}", res, res == Result::Ok(Map { "r": 1 }))
    // const maps are lazily initialized once and deep-cloned on use.
    var cm = CM
    cm.insert("z", 9)
    var ca = CA
    ca["a"].push(3)
    let ck = CM.keys()
    println("CM={} cm={} CA={} ca={} ck={}", CM, cm, CA, ca, ck)
    println("const_eq={} const_get={} const_len={}", CM == Map { "x": 1, "y": 2 },
        CM.get("y"), len(CM))
    // Map parameters and returns are passed/returned by value.
    var src = Map { "a": 1 }
    let ret = take_map(src)
    println("src={} ret={}", src, ret)
    println("made={}", make_map())
    // Function values and closures as map values.
    var fm: Map<String, fn (Int) -> Int> = Map {}
    fm.insert("inc", |x| x + 1)
    fm["double"] = |x| x * 2
    var fm2 = fm
    fm2["triple"] = |x| x * 3
    println("fm={}", fm)
    println("fm_calls={} {} {}", fm["inc"](5), fm["double"](5), fm.get("inc").unwrap()(10))
    println("fm2_calls={} {} {}", fm2["inc"](6), fm2["triple"](6),
        fm2.get("double").unwrap()(7))
    // A closure captures its map by value at creation time.
    var captured = Map { "c": 1 }
    let clo = || captured["c"]
    captured["c"] = 2
    println("clo={} cap={}", clo(), captured)
    // filled_array produces independent map values.
    var fa = filled_array(Map { "k": 0 }, 2)
    fa[0]["k"] = 10
    fa[1].insert("x", 1)
    println("fa={}", fa)
    // Unit map values are allowed (Map<String, Unit>).
    var um: Map<String, Unit> = Map {}
    um.insert("u", noop())
    println("um={} eq={}", um, um == Map { "u": noop() })
    0
}
