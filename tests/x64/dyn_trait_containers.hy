// dyn Trait containers and dispatch edges: dyn in arrays/Map/Option/Result/
// Box/struct fields, nested dyn, dyn equality through containers, Float
// receivers with multi-argument default methods (>8 ABI args), generics
// instantiated with dyn, closures capturing dyn, <unprintable> payloads.

trait Show { fn show(self) -> String }

trait Calc {
    fn base(self) -> Int
    fn add(self, a: Int, b: Int) -> Int { self.base() + a + b }
    fn many(self, a: Int, b: Int, c: Int, d: Int, e: Int, f: Int, g: Int, h: Int, i: Int) -> Int {
        self.base() + a + b + c + d + e + f + g + h + i
    }
    fn manyf(self, a: Float, b: Float, c: Float, d: Float, e: Float, f: Float, g: Float, h: Float, i: Float, j: Float) -> Float {
        float(self.base()) + a + b + c + d + e + f + g + h + i + j
    }
    fn scaled(self, k: Float) -> Float { float(self.base()) * k }
    fn as_dyn(self) -> dyn Calc { self }
}

struct Thing { n: Int, label: String }
struct Outer { inner: dyn Show }
struct Wrap<T> { v: T }
struct WithFn { f: fn (Int) -> Int, label: String }
struct WithChan { ch: Channel<Int>, label: String }

impl Show for Thing {
    fn show(self) -> String { self.label + str(self.n) }
}

impl Show for Int {
    fn show(self) -> String { "i" + str(self) }
}

impl Show for Float {
    fn show(self) -> String { "f" + str(self) }
}

impl Show for String {
    fn show(self) -> String { "s:" + self }
}

impl Show for Outer {
    fn show(self) -> String { "O(" + self.inner.show() + ")" }
}

impl Show for WithFn {
    fn show(self) -> String { self.label }
}

impl Show for WithChan {
    fn show(self) -> String { self.label }
}

impl <T: Show> Show for Wrap<T> {
    fn show(self) -> String { "W(" + self.v.show() + ")" }
}

impl Calc for Thing {
    fn base(self) -> Int { self.n }
}

impl Calc for Int {
    fn base(self) -> Int { self }
}

impl Calc for Float {
    fn base(self) -> Int { self.to_int() }
}

fn call_show<T: Show>(x: T) -> String { x.show() }

fn show_all(xs: Array<dyn Show>) -> String {
    var out = ""
    for x in xs {
        out = out + "[" + x.show() + "]"
    }
    out
}

fn main() {
    // Trait objects in arrays, maps, Option/Result and generic structs.
    let arr: Array<dyn Show> = [Thing { n: 1, label: "t" }, 2, 3.5, "s"]
    println("arr: {}", show_all(arr))
    let m: Map<String, dyn Show> = Map { "a": Thing { n: 2, label: "m" }, "b": 9 }
    println("map: {} {}", m["a"].show(), m["b"].show())
    let opt: Option<dyn Show> = Option::Some(Thing { n: 3, label: "o" })
    let res: Result<dyn Show, String> = Result::Ok(4)
    println("option_result: {} {} {}", opt.unwrap().show(), res.unwrap().show(),
        opt == Option::Some(Thing { n: 3, label: "o" }))
    // dyn equality: same type structural, different concrete type false.
    let d1: dyn Show = Thing { n: 2, label: "x" }
    let d2: dyn Show = Thing { n: 2, label: "x" }
    let d3: dyn Show = Thing { n: 3, label: "x" }
    let d4: dyn Show = 2
    println("eq: {} {} {} {}", d1 == d2, d1 == d3, d1 == d4, d1 != d3)
    let di2: dyn Show = 2
    let df: dyn Show = 1.5
    let df2: dyn Show = 1.5
    let ds: dyn Show = "txt"
    let ds2: dyn Show = "txt"
    println("prim: {} {} {} {}", d4, df, ds, di2)
    println("prim_eq: {} {} {} {}", d4 == di2, df == df2, ds == ds2, d4 == df)
    let opt_eq = Option::Some(d1) == Option::Some(d2)
    let opt_neq = Option::Some(d1) == Option::Some(d4)
    println("opt_eq: {} {}", opt_eq, opt_neq)
    let m2: Map<String, dyn Show> = Map { "a": Thing { n: 1, label: "t" }, "b": 2 }
    let m3: Map<String, dyn Show> = Map { "b": 2, "a": Thing { n: 1, label: "t" } }
    println("map_eq: {} {}", m2 == m3, m2 == Map { "a": 3, "b": 2 })
    let arr2: Array<dyn Show> = [Thing { n: 1, label: "t" }, 2]
    let arr3: Array<dyn Show> = [Thing { n: 1, label: "t" }, 2]
    println("arr_eq: {}", arr2 == arr3)
    // Box<dyn>: value semantics across copies/get/set, structural equality.
    var boxed: Box<dyn Show> = Box::new(Thing { n: 5, label: "b" })
    let box_copy = boxed
    let got = boxed.get()
    let box_before: Box<dyn Show> = Box::new(Thing { n: 5, label: "b" })
    boxed.set("set")
    println("box_dyn: {} {} {} {}", boxed.get().show(), box_copy.get().show(), got.show(), box_before == Box::new(Thing { n: 5, label: "b" }))
    println("box_dyn_eq: {}", boxed == box_before)
    // Nested dyn: a trait object whose payload contains another trait object.
    let outer: dyn Show = Outer { inner: Thing { n: 7, label: "o" } }
    println("nested: {} {}", outer, outer.show())
    println("nested_eq: {} {}", outer == Outer { inner: Thing { n: 7, label: "o" } },
        outer == Outer { inner: Thing { n: 8, label: "o" } })
    // Float receiver dispatch and >8 arguments via default methods.
    let f: dyn Calc = 3.5
    println("float_calc: {} {} {} {}", f.base(), f.scaled(0.5), f.add(1, 2),
        f.many(1, 2, 3, 4, 5, 6, 7, 8, 9))
    println("float_manyf: {} {}", f.manyf(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0),
        f.as_dyn().base())
    let t: dyn Calc = Thing { n: 10, label: "c" }
    println("thing_calc: {} {} {}", t.scaled(0.5), t.many(1, 2, 3, 4, 5, 6, 7, 8, 9),
        t.manyf(1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0))
    let i: dyn Calc = 3
    println("int_calc: {} {} {}", i.add(4, 5), i.scaled(1.5), i.as_dyn().add(1, 1))
    // Generic helpers instantiated with dyn and generic structs of dyn.
    let w: Wrap<dyn Show> = Wrap { v: Thing { n: 8, label: "w" } }
    println("generic: {} {} {}", call_show(Thing { n: 6, label: "g" }), call_show(box_copy.get()), w.show())
    println("wrap_fmt: {}", w)
    // Closures capturing and accepting dyn.
    let cap: dyn Show = Thing { n: 9, label: "cap" }
    let fct = |k: Int| cap.show() + "#" + str(k)
    let idfn = |x: dyn Show| x
    println("closure: {} {} {}", fct(1), call_show(cap), idfn(Thing { n: 11, label: "id" }).show())
    // Payloads with function fields format structurally; payloads without a
    // printable helper render as <unprintable> while method dispatch works.
    let wf: dyn Show = WithFn { f: |x: Int| x + 1, label: "wf" }
    println("wf: {} {}", wf, wf.show())
    let wc: dyn Show = WithChan { ch: channel(), label: "wc" }
    println("wc: {} {}", wc, wc.show())
}
