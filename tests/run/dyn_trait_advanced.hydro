// dyn Trait advanced: default methods returning dyn, method chains, closures
// capturing/accepting dyn, generic helpers instantiated with dyn, generic
// structs, Float receiver payloads, recursive dyn structures, Box<dyn> and
// trait methods taking/returning dyn aggregates.

trait Show {
    fn show(self) -> String
}

trait Chain {
    fn base(self) -> String
    fn wrap(self) -> String { "[" + self.base() + "]" }
    fn twice(self) -> String { self.wrap() + self.wrap() }
    fn as_dyn(self) -> dyn Chain { self }
}

trait Factory {
    fn make(self, n: Int) -> dyn Show
    fn describe(self) -> String { "made:" + self.make(1).show() }
}

trait Combiner {
    fn combine(self, other: dyn Show) -> String
    fn scale(self, k: Float) -> Float
}

trait Pack {
    fn pack(self) -> Array<dyn Show>
        fn first_show(self) -> String { self.pack()[0].show() }
}

struct A { x: Int }
struct B { s: String }
struct Node { v: Int, next: Option<dyn Show> }
struct Wrap<T> { v: T }
struct Maker { base: Int }

impl Show for A {
    fn show(self) -> String { "A" + str(self.x) }
}

impl Show for B {
    fn show(self) -> String { "B" + self.s }
}

impl Show for Int {
    fn show(self) -> String { "i" + str(self) }
}

impl Show for Float {
    fn show(self) -> String { "f" + str(self) }
}

impl Show for Node {
    fn show(self) -> String {
        match self.next {
            Option::Some(n) => str(self.v) + "->" + n.show(),
            Option::None => str(self.v),
        }
    }
}

impl Show for Maker {
    fn show(self) -> String { "M" + str(self.base) }
}

impl <T: Show> Show for Wrap<T> {
    fn show(self) -> String { "Wrap(" + self.v.show() + ")" }
}

impl Chain for A {
    fn base(self) -> String { "A" + str(self.x) }
}

impl Chain for Node {
    fn base(self) -> String { "N" + self.show() }
}

impl Chain for Int {
    fn base(self) -> String { "i" + str(self) }
}

impl Factory for Maker {
    fn make(self, n: Int) -> dyn Show { A { x: self.base + n } }
}

impl Factory for A {
    fn make(self, n: Int) -> dyn Show { B { s: "A" + str(self.x) + "-" + str(n) } }
}

impl Combiner for A {
    fn combine(self, other: dyn Show) -> String { self.show() + "+" + other.show() }
    fn scale(self, k: Float) -> Float { float(self.x) * k }
}

impl Combiner for Float {
    fn combine(self, other: dyn Show) -> String { self.show() + "+" + other.show() }
    fn scale(self, k: Float) -> Float { self * k }
}

impl Combiner for B {
    fn combine(self, other: dyn Show) -> String { other.show() + "+" + self.show() }
    fn scale(self, k: Float) -> Float { k }
}

impl Pack for A {
    fn pack(self) -> Array<dyn Show> { [self, B { s: "pack" }] }
}

fn show_all<T: Show>(items: Array<T>) -> String {
    var out = ""
    for it in items {
        out = out + it.show() + ";"
    }
    out
}

fn show_calls<T: Show>(x: T) -> String {
    "call(" + x.show() + ")"
}

fn twice_chain<T: Chain>(x: T) -> String {
    x.twice()
}

fn make_dyn_chain<T: Chain>(x: T) -> dyn Chain {
    x
}

fn id<T>(x: T) -> T {
    x
}

fn describe_wrap<T: Show>(w: Wrap<T>) -> String {
    w.v.show()
}

fn main() -> Int {
    let c: dyn Chain = A { x: 2 }
    println("{}", c.twice())
    println("{}", c.as_dyn().wrap())
    println("{}", twice_chain(c))
    println("{}", make_dyn_chain(A { x: 3 }).wrap())
    let cn: dyn Chain = Node { v: 1, next: Option::Some(A { x: 9 }) }
    println("{}", cn.base())

    let fac: dyn Factory = Maker { base: 10 }
    println("{}", fac.make(5).show())
    println("{}", fac.describe())
    let fac2: dyn Factory = A { x: 4 }
    println("{}", fac2.describe())

    let comb: dyn Combiner = A { x: 3 }
    println("{}", comb.combine(B { s: "b" }))
    println("{}", comb.scale(2.5))
    let fcomb: dyn Combiner = 1.5
    println("{}", fcomb.scale(2.0))
    println("{}", fcomb.combine(A { x: 1 }))
    let bcomb: dyn Combiner = B { s: "bx" }
    println("{} {}", bcomb.combine(A { x: 5 }), bcomb.scale(9.5))

    let pk: dyn Pack = A { x: 1 }
    println("{}", pk.first_show())
    let packed = pk.pack()
    println("{} {} {}", packed.len(), packed[0].show(), packed[1].show())

    let captured: dyn Show = A { x: 7 }
    let closure = |k: Int| captured.show() + "#" + str(k)
    println("{}", closure(2))
    let idfn = |x: dyn Show| x
    println("{}", idfn(B { s: "lam" }).show())
    let map_arr: Array<dyn Show> = [A { x: 1 }, B { s: "m" }, 3]
    let mapd = map_arr.map(|x: dyn Show| "(" + x.show() + ")")
    println("{}", mapd.len())
    for s in mapd {
        println("{}", s)
    }

    let arr: Array<dyn Show> = [A { x: 1 }, B { s: "z" }, 2.5]
    println("{}", show_all(arr))
    println("{}", show_calls(A { x: 8 }))
    let one: dyn Show = A { x: 42 }
    println("{}", show_calls(one))
    let same = id(one)
    println("{}", same.show())
    let show_fn: fn (dyn Show) -> String = show_calls
    println("{}", show_fn(A { x: 11 }))

    let w: Wrap<dyn Show> = Wrap { v: B { s: "w" } }
    println("{}", w.show())
    println("{}", describe_wrap(w))
    let wi: Wrap<dyn Show> = Wrap { v: 4 }
    println("{}", describe_wrap(wi))

    let list: dyn Show = Node { v: 1, next: Option::Some(Node { v: 2, next: Option::Some(A { x: 3 }) }) }
    println("{}", list.show())

    var boxed: Box<dyn Show> = Box::new(A { x: 6 })
    let snapshot = boxed
    let peek = boxed.get()
    boxed.set(B { s: "set" })
    println("{} {} {}", boxed.get().show(), snapshot.get().show(), peek.show())
    let existing: dyn Show = A { x: 12 }
    let boxed2: Box<dyn Show> = Box::new(existing)
    println("{} {}", boxed2.get().show(), existing.show())

    let m: Map<String, dyn Show> = Map { "a": A { x: 1 }, "b": B { s: "bb" } }
    println("{}", m["b"].show())
    let opt: Option<dyn Show> = Option::Some(9)
    println("{}", opt.unwrap().show())
    0
}
