// Associated types and generic trait methods edge cases: self-referential and
// nested projections, qualified <T as Trait>::Item syntax, projections in
// struct/enum/alias/Option/Array/Map types, generic impls with associated
// types, impl targets beyond structs (primitives and Box<T>), generic trait
// methods with defaults/overrides and method-level bounds, and default
// methods calling other (possibly overridden) trait methods.
trait Show { fn show(self) -> String }
impl Show for Int { fn show(self) -> String { "i" + str(self) } }
impl Show for String { fn show(self) -> String { "s" + self } }
impl Show for Bool { fn show(self) -> String { if self { "true" } else { "false" } } }

trait Container {
    type Item: Show;
    type Meta: Show;
    fn first(self) -> Option<Self::Item>;
    fn meta(self) -> Self::Meta;
    fn describe(self) -> String {
        match self.first() {
            Option::Some(v) => "first=" + v.show(),
            Option::None => "empty",
        }
    }
    fn is_empty(self) -> Bool {
        match self.first() {
            Option::Some(_) => false,
            Option::None => true,
        }
    }
    fn pair_meta(self) -> String { self.meta().show() + ":" + self.describe() }
    fn get_or(self, fallback: Self::Item) -> Self::Item {
        match self.first() {
            Option::Some(v) => v,
            Option::None => fallback,
        }
    }
    fn map_each<U: Show>(self, f: fn (Self::Item) -> U) -> String {
        match self.first() {
            Option::Some(v) => f(v).show(),
            Option::None => "none",
        }
    }
    fn twice_each<U: Show>(self, f: fn (Self::Item) -> U) -> String {
        self.map_each(f) + "|" + self.map_each(f)
    }
}

trait Named {
    type Item;
    fn name(self) -> String;
}

struct Wrap { value: Int }
struct Tag { name: String }
struct Empty {}
struct Boxed<T> { value: T }

impl Container for Wrap {
    type Item = Int;
    type Meta = String;
    fn first(self) -> Option<Self::Item> { Option::Some(self.value) }
    fn meta(self) -> Self::Meta { "wrap" }
}
impl Named for Wrap {
    type Item = String;
    fn name(self) -> String { "named-wrap" }
}
impl Container for Tag {
    type Item = String;
    type Meta = Int;
    fn first(self) -> Option<Self::Item> { Option::Some(self.name) }
    fn meta(self) -> Self::Meta { 42 }
    fn describe(self) -> String { "tag:" + self.name }
}
impl Container for Empty {
    type Item = Int;
    type Meta = Bool;
    fn first(self) -> Option<Self::Item> { Option::None }
    fn meta(self) -> Self::Meta { self.is_empty() }
}
impl Container for Int {
    type Item = Int;
    type Meta = String;
    fn first(self) -> Option<Self::Item> { Option::Some(self) }
    fn meta(self) -> Self::Meta { "int" }
}
impl Container for Box<Int> {
    type Item = Int;
    type Meta = Bool;
    fn first(self) -> Option<Self::Item> { Option::Some(self.get()) }
    fn meta(self) -> Self::Meta { true }
}
impl <T: Show> Container for Boxed<T> {
    type Item = T;
    type Meta = String;
    fn first(self) -> Option<Self::Item> { Option::Some(self.value) }
    fn meta(self) -> Self::Meta { "boxed-" + self.value.show() }
}

trait Has {
    type Inner: Container;
    fn inner(self) -> Self::Inner;
}
struct Outer { inner: Boxed<String> }
impl Has for Outer {
    type Inner = Boxed<String>;
    fn inner(self) -> Self::Inner { self.inner }
}
struct OuterWrap { inner: Wrap }
impl Has for OuterWrap {
    type Inner = Wrap;
    fn inner(self) -> Self::Inner { self.inner }
}

trait Two {
    type A;
    type B;
    fn a(self) -> Self::A;
    fn b(self) -> Self::B;
}
struct SelfRef { x: Int }
impl Two for SelfRef {
    type A = Self::B;
    type B = Int;
    fn a(self) -> Self::A { self.x + 1 }
    fn b(self) -> Self::B { self.x }
}

trait Mapper {
    type Output: Show;
    fn value(self) -> Int;
    fn out(self) -> Self::Output;
    fn map_with<U>(self, f: fn (Int) -> U) -> U { f(self.value()) }
    fn map_show<U: Show>(self, f: fn (Int) -> U) -> String { "m" + f(self.value()).show() }
    fn chain<U: Show>(self, tag: String, x: U) -> String { tag + ":" + self.out().show() + ":" + x.show() }
    fn wrap_show<U: Show>(self, f: fn (Int) -> U) -> String { "{" + self.map_show(f) + "}" }
}
struct Inc { base: Int }
impl Mapper for Inc {
    type Output = Int;
    fn value(self) -> Int { self.base }
    fn out(self) -> Self::Output { self.base + 1 }
}
struct Dec { base: Int }
impl Mapper for Dec {
    type Output = String;
    fn value(self) -> Int { 0 - self.base }
    fn out(self) -> Self::Output { "d" + str(self.base) }
    fn map_with<U>(self, f: fn (Int) -> U) -> U { f(self.value() * 10) }
    fn map_show<U: Show>(self, f: fn (Int) -> U) -> String { "o" + f(self.value() * 2).show() }
}
impl <T: Show> Mapper for Boxed<T> {
    type Output = T;
    fn value(self) -> Int { 7 }
    fn out(self) -> Self::Output { self.value }
}

trait Combiner {
    type T;
    fn combine(self, a: Self::T, b: Self::T) -> Self::T;
}
struct Concat {}
impl Combiner for Concat {
    type T = String;
    fn combine(self, a: String, b: String) -> String { a + b }
}
struct Add {}
impl Combiner for Add {
    type T = Int;
    fn combine(self, a: Int, b: Int) -> Int { a + b }
}

trait WrapShow {
    type Item;
    fn wfirst(self) -> Option<Self::Item>;
    fn map_item<U: Show>(self, f: fn (Self::Item) -> U) -> String {
        match self.wfirst() {
            Option::Some(v) => f(v).show(),
            Option::None => "none",
        }
    }
    fn twice<U: Show>(self, f: fn (Self::Item) -> U) -> String {
        self.map_item(f) + "/" + self.map_item(f)
    }
}
impl WrapShow for Wrap {
    type Item = Int;
    fn wfirst(self) -> Option<Self::Item> { Option::Some(self.value) }
}
impl WrapShow for Tag {
    type Item = String;
    fn wfirst(self) -> Option<Self::Item> { Option::Some(self.name) }
}
impl <T: Show> WrapShow for Boxed<T> {
    type Item = T;
    fn wfirst(self) -> Option<Self::Item> { Option::Some(self.value) }
}

type WrapItem = <Wrap as Container>::Item;
type BoxedStringItem = <Boxed<String> as Container>::Item;
type OuterInner = Outer::Inner;
type NamedWrapItem = <Wrap as Named>::Item;

struct Holder {
    item: <Wrap as Container>::Item,
    items: Array << Wrap as Container >::Item >,
    maybe: Option << Wrap as Container >::Item >,
    m: Map<String, <Wrap as Container>::Item>,
    boxed: <Boxed<String> as Container>::Item,
    alias: WrapItem,
    nested: OuterInner,
    named: NamedWrapItem,
    tag_item: <Tag as Container>::Item,
}

enum Mixed {
    W( <Wrap as Container>::Item),
    T( <Tag as Container>::Item),
    S(String),
    B(Boxed<String>),
}

fn first_of<T: Container>(c: T) -> Option<T::Item> { c.first() }
fn meta_of<T: Container>(c: T) -> T::Meta { c.meta() }
fn describe_of<T: Container>(c: T) -> String { c.describe() }
fn pair_meta_of<T: Container>(c: T) -> String { c.pair_meta() }
fn show_first<T: Container>(c: T) -> String {
    match c.first() {
        Option::Some(v) => v.show(),
        Option::None => "none",
    }
}
fn get_or_any<T: Container>(c: T, d: T::Item) -> T::Item { c.get_or(d) }
fn nested_first<T: Has>(h: T) -> Option<T::Inner::Item> { h.inner().first() }
fn nested_meta<T: Has>(h: T) -> <T::Inner as Container>::Meta { h.inner().meta() }
fn nested_describe<T: Has>(h: T) -> String { h.inner().describe() }
fn qualified_wrap(w: Wrap) -> <Wrap as Container>::Item { w.value }
fn qualified_named(w: Wrap) -> <Wrap as Named>::Item { w.name() }
fn qualified_boxed(b: Boxed<String>) -> <Boxed<String> as Container>::Item { b.value }
fn combine_twice<C: Combiner>(c: C, x: C::T) -> C::T { c.combine(x, x) }
fn apply_twice<M: Mapper>(m: M, delta: Int) -> Int { m.map_with(|v| v + delta) }
fn describe_map<M: Mapper>(m: M) -> String { m.chain("c", m.value()) }
fn show_map<M: Mapper>(m: M) -> String { m.map_show(|v| v * 3) }
fn wrap_show_map<M: Mapper>(m: M) -> String { m.wrap_show(|v| "q" + str(v)) }
fn boxed_first_tag<T: Show>(b: Boxed<T>) -> String {
    match b.first() {
        Option::Some(v) => v.show(),
        Option::None => "none",
    }
}
fn all_firsts<T: Container>(items: Array<T>) -> Array<T::Item> {
    var out: Array<T::Item> = []
    var i = 0
    while i < items.len() {
        match items[i].first() {
            Option::Some(v) => out.push(v),
            Option::None => {},
        }
        i = i + 1
    }
    out
}
fn map_first<T: Container, U: Show>(c: T, f: fn (T::Item) -> U) -> String {
    match c.first() {
        Option::Some(v) => f(v).show(),
        Option::None => "none",
    }
}

fn sec_containers() {
    let w = Wrap { value: 7 }
    let t = Tag { name: "news" }
    let e = Empty {}
    println("{} {} {}", w.describe(), w.is_empty(), w.meta().show())
    println("{} {} {}", t.describe(), t.is_empty(), t.meta().show())
    println("{} {} {}", e.describe(), e.is_empty(), e.meta().show())
    println("{} {}", w.pair_meta(), t.pair_meta())
    println("named {} {} {}", w.name(), qualified_named(w), w.name())
    let q: <Wrap as Container>::Item = 10
    let qn: <Wrap as Named>::Item = "nn"
    let qb: <Boxed<String> as Container>::Item = "bb"
    let qbi: BoxedStringItem = qb
    println("q {} {} {} {}", q, qn, qb, qbi)
    println("qual {} {} {}", qualified_wrap(w), qualified_boxed(Boxed { value: "bx" }), qualified_named(w))

    let bi = Boxed { value: 5 }
    let bs = Boxed { value: "hi" }
    let bb = Boxed { value: true }
    println("boxed {} {} {}", bi.meta(), bs.meta(), bb.meta())
    println("bfirst {} {} {}", first_of(bi).unwrap(), first_of(bs).unwrap(), first_of(bb).unwrap())
    println("bdesc {} {} {}", describe_of(bi), describe_of(bs), describe_of(bb))
    println("bmeta {} {} {}", meta_of(bi).show(), meta_of(bs).show(), meta_of(bb).show())
    println("bshow {} {} {}", show_first(bi), show_first(bs), show_first(bb))
    println("boxed_tag {} {}", boxed_first_tag(bi), boxed_first_tag(bs))
    println("getor {} {} {}", get_or_any(Wrap { value: 8 }, 99), get_or_any(Empty {}, 77), get_or_any(bs, "z"))
    println("geneach {} {} {}", bi.map_each(|x| x + 1), bs.map_each(|s| "t" + s), bb.twice_each(|x| !x))
    let wraps = [Wrap { value: 1 }, Wrap { value: 2 }]
    let boxes = [Boxed { value: "a" }, Boxed { value: "b" }]
    let empties = [Empty {}, Empty {}]
    println("allfirsts {} {} {}", all_firsts(wraps), all_firsts(boxes), all_firsts(empties))
    println("mapfirst {} {} {}", map_first(Wrap { value: 5 }, |x: Int| x * 3), map_first(bs, |s: String| "[" + s + "]"), map_first(Empty {}, |x: Int| x + 1))

    let o = Outer { inner: Boxed { value: "deep" } }
    let ow = OuterWrap { inner: Wrap { value: 9 } }
    println("nested {} {} {}", nested_first(o).unwrap(), nested_describe(o), nested_meta(o).show())
    println("nestedw {} {} {}", nested_first(ow).unwrap(), nested_describe(ow), nested_meta(ow).show())

    let sr = SelfRef { x: 4 }
    let a: SelfRef::A = sr.a()
    let b: SelfRef::B = sr.b()
    println("selfref {} {}", a, b)
}

fn sec_mapper() {
    let inc = Inc { base: 5 }
    let dec = Dec { base: 4 }
    let bm = Boxed { value: "z" }
    println("inc {} {} {} {} {}", inc.map_with(|v| v * 10), apply_twice(inc, 2), describe_map(inc), show_map(inc), wrap_show_map(inc))
    println("dec {} {} {} {} {}", dec.map_with(|v| v + 100), apply_twice(dec, 2), describe_map(dec), show_map(dec), wrap_show_map(dec))
    println("bm {} {} {} {}", bm.map_with(|v| v), describe_map(bm), show_map(bm), wrap_show_map(bm))
    let oi: <Inc as Mapper>::Output = inc.out()
    let os: <Dec as Mapper>::Output = dec.out()
    let ob: Dec::Output = dec.out()
    let bb: Boxed<String>::Output = bm.out()
    println("outs {} {} {} {}", oi, os, ob, bb)

    let c = Concat {}
    let ad = Add {}
    println("combine {} {}", combine_twice(c, "ab"), combine_twice(ad, 21))

    let w = Wrap { value: 7 }
    let t = Tag { name: "news" }
    let b = Boxed { value: 4 }
    println("wrap_item {} {}", w.map_item(|x| x + 1), w.twice(|x| "v" + str(x)))
    println("tag_item {} {}", t.map_item(|x| "t" + x), t.twice(|x| x.len()))
    println("box_item {} {}", b.map_item(|x| x * 2), b.twice(|x| x > 3))
}

fn sec_aggregates() {
    let h = Holder {
        item: 3,
        items: [1, 2, 3],
        maybe: Option::Some(4),
        m: Map { "k": 5 },
        boxed: "str",
        alias: 6,
        nested: Boxed { value: "nested" },
        named: "named",
        tag_item: "tag",
    }
    println("{} {} {} {} {} {} {} {} {}", h.item, h.items.len(), h.maybe.unwrap(), h.m["k"], h.boxed, h.alias, h.nested.value, h.named, h.tag_item)
    let mixed: Array<Mixed> = [Mixed::W(1), Mixed::T("t"), Mixed::S("s"), Mixed::B(Boxed { value: "bx" })]
    var i = 0
    while i < mixed.len() {
        match mixed[i] {
            Mixed::W(v) => println("W {}", v),
            Mixed::T(v) => println("T {}", v),
            Mixed::S(v) => println("S {}", v),
            Mixed::B(v) => println("B {}", v.value),
        }
        i = i + 1
    }
    let intval: Int = 12
    println("prim {} {} {}", intval.describe(), intval.meta(), first_of(intval).unwrap())
    let bx = Box::new(33)
    println("boxprim {} {}", bx.describe(), bx.first().unwrap())
}

fn main() {
    sec_containers()
    sec_mapper()
    sec_aggregates()
}
