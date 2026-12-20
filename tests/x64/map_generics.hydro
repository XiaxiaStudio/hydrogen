struct Box<T> {
    value: T,
}

struct Pair<A, B> {
    a: A,
    b: B,
}

enum Wrap<T> {
    One(T),
    Two(T, T),
}

struct Key {
    a: Int,
    b: String,
}

trait Show {
    fn show(self) -> String
}

struct Named {
    n: String,
    m: Map<String, Int>,
}

impl Show for Named {
    fn show(self) -> String { format("Named({}, {})", self.n, self.m) }
}

impl <T> Box<T> {
    fn get(self) -> T { self.value }
}

impl Box<Map<String, Int>> {
    fn total(self) -> Int {
        var s = 0
        for k in self.value.keys() {
            s += self.value[k]
        }
        s
    }
}

fn map_id<T>(m: Map<String, T>) -> Map<String, T> { m }

fn map_pair<K, V>(k: K, v: V) -> Map<K, V> {
    var m: Map<K, V> = Map {}
    m.insert(k, v)
    m
}

fn insert_generic<V>(m: Map<String, V>, k: String, v: V) -> Map<String, V> {
    var c = m
    c.insert(k, v)
    c
}

fn one<K, V>(k: K, v: V) -> Map<K, V> {
    Map { k: v }
}

fn pair_get<K, V>(m: Map<K, V>, k: K) -> Option<V> { m.get(k) }

fn call_it(f: fn (Map<String, Int>) -> Int, m: Map<String, Int>) -> Int { f(m) }

fn getopt(ok: Bool) -> Option<Map<String, Int>> {
    if ok { Option::Some(Map { "v": 1, "w": 2 }) } else { Option::None }
}

fn getres(ok: Bool) -> Result<Map<String, Int>, String> {
    if ok { Result::Ok(Map { "v": 3 }) } else { Result::Err("bad") }
}

fn tryopt(ok: Bool) -> Option<Map<String, Int>> {
    let m = getopt(ok)?
    var c = m
    c.insert("extra", 9)
    Option::Some(c)
}

fn tryres(ok: Bool) -> Result<Map<String, Int>, String> {
    let m = getres(ok)?
    var c = m
    c.insert("extra", 9)
    Result::Ok(c)
}

fn main() -> Int {
    // Generic struct with a Map payload; copies are independent.
    let b = Box { value: Map { "a": 1, "b": 2 } }
    var b2 = b
    b2.value["a"] = 10
    b2.value.insert("c", 3)
    println("b={} b2={} total={} get={}", b.value, b2.value, b2.total(), b2.get())
    let p = Pair { a: Map { "x": 1 }, b: [Map { "y": 2 }] }
    var p2 = p
    p2.a["x"] = 9
    p2.b[0]["y"] = 8
    println("p={} p2={}", p, p2)
    // Generic enum with Map payloads.
    let w: Wrap<Map<String, Int>> = Wrap::Two(Map { "i": 1 }, Map { "i": 2 })
    var w2 = w
    match w2 {
        Wrap::One(m) => println("one {}", m),
        Wrap::Two(a, b) => {
            var ma = a
            ma["i"] = 100
            println("two {} {}", ma, b)
        },
    }
    println("w_eq={}", w == Wrap::Two(Map { "i": 1 }, Map { "i": 2 }))
    let w3: Wrap<Map<String, Int>> = Wrap::One(Map { "i": 9 })
    println("w3={} weq={}", w3, w3 == Wrap::One(Map { "i": 9 }))
    // Generic functions with Map values (several element types).
    println("ids={} {} {} {}", map_id(Map { "k": 5 }), map_id(Map { "k": "v" }),
        map_id(Map { "k": 1.5 }), map_id(Map { "k": [1, 2] }))
    let k1 = map_pair("key", 7)
    let k2 = map_pair(1.5, "one")
    let k3 = map_pair(true, [1])
    println("pairs={} {} {}", k1, k2, k3)
    let ig = insert_generic(Map { "a": 1 }, "b", 2)
    println("ig={}", ig)
    // Aggregate key types reachable through generic instantiation.
    let km = one(Key { a: 1, b: "x" }, 42)
    var km2 = km
    km2.insert(Key { a: 2, b: "y" }, 43)
    println("km={} km2={} get={} pair={}", km, km2, km.get(Key { a: 1, b: "x" }),
        pair_get(km, Key { a: 1, b: "x" }))
    let akm = one( [1, 2], "arr")
    println("akm={} get={}", akm, akm.get( [1, 2]))
    // Trait methods on a struct containing a map.
    let nm = Named { n: "x", m: Map { "a": 1 } }
    println("show={}", nm.show())
    // Closures with map parameters/results and higher-order calls.
    println("call={}", call_it(|m| {
            var s = 0
            for k in m.keys() {
                s += m[k]
            }
            s * 2
        }, Map { "a": 1, "b": 2 }))
    let mk = |n: Int| Map { "n": n }
    println("closure_map={}", mk(5))
    let apply = |m: Map<String, Int>, f: fn (Int) -> Int| -> Map<String, Int> {
        var c = m
        c["a"] = f(c["a"])
        c
    }
    println("apply={}", apply(Map { "a": 3 }, |x| x * 10))
    // Array higher-order methods producing/consuming maps.
    let arr = [1, 2, 3]
    println("am={}", arr.map(|i| Map { "i": i }))
    println("filtered={}", arr.filter(|i| i > 1).map(|i| Map { "i": i }))
    println("reduced={}", arr.reduce(0, |acc, i| acc + Map { "i": i } ["i"]))
    println("found={}", [Map { "a": 1 }, Map { "a": 2 }].find(|m| m["a"] == 2))
    println("any={} all={}", [Map { "a": 1 }].any(|m| m["a"] == 1),
        [Map { "a": 1 }].all(|m| m["a"] == 1))
    // Option/Result higher-order methods with Map payloads.
    let om: Option<Map<String, Int>> = Option::Some(Map { "o": 1 })
    let om2 = om.map(|m| {
            var c = m
            c.insert("x", 2)
            c
        })
    println("om2={} andthen={}", om2,
        om.and_then(|m| Option::Some(Map { "z": m["o"] + 1 })))
    let orr: Result<Map<String, Int>, String> = Result::Ok(Map { "r": 1 })
    let orr2 = orr.map(|m| {
            var c = m
            c.insert("y", 3)
            c
        })
    let orr3: Result<Map<String, Int>, String> = Result::Err("e")
    println("orr2={} orr4={}", orr2, orr3.map_err(|e| e + "!"))
    // `?` and let-else-style bindings with Map payloads.
    println("tryopt={} {} tryres={} {}", tryopt(true), tryopt(false), tryres(true),
        tryres(false))
    let oa = getopt(true)
    if let Option::Some(m) = oa {
        println("iflet={}", m)
    } else {
        println("iflet none")
    }
    let ob = getopt(false)
    if let Option::Some(m) = ob {
        println("bad {}", m)
    } else {
        println("iflet none")
    }
    var ws = [Option::Some(Map { "n": 1 }), Option::Some(Map { "n": 2 }), Option::None]
    var i = 0
    while i < ws.len() {
        while let Option::Some(m) = ws[i] {
            println("whilelet i={} m={}", i, m)
            break
        }
        i += 1
    }
    // Guard referencing a map scrutinee.
    let mm = Map { "g": 1 }
    match mm {
        _ if mm["g"] == 1 => println("guard_hit={}", mm),
        _ => println("guard_miss"),
    }
    0
}
