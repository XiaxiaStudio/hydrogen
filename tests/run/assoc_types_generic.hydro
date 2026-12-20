trait Show { fn show(self) -> String }
impl Show for Int { fn show(self) -> String { "i" + str(self) } }
impl Show for String { fn show(self) -> String { "s" + self } }

trait Container {
    type Item: Show;
    fn first(self) -> Option<Self::Item>;
    fn show_first(self) -> String {
        match self.first() {
            Option::Some(v) => v.show(),
            Option::None => "none",
        }
    }
}

struct Boxed<T> { value: T }

impl <T: Show> Container for Boxed<T> {
    type Item = T;
    fn first(self) -> Option<Self::Item> { Option::Some(self.value) }
}

struct Wrap { value: Int }

impl Container for Wrap {
    type Item = Int;
    fn first(self) -> Option<Self::Item> { Option::Some(self.value) }
}

// Projection types in struct fields, arrays, Option, aliases and signatures.
struct Holder {
    item: Wrap::Item,
    items: Array<Wrap::Item>,
    maybe: Option<Wrap::Item>,
    alias_field: WrapItem,
}

type WrapItem = Wrap::Item

struct Outer { inner: Boxed<String> }

trait Has {
    type Inner: Container;
    fn inner(self) -> Self::Inner;
}

impl Has for Outer {
    type Inner = Boxed<String>;
    fn inner(self) -> Self::Inner { self.inner }
}

fn first_of<T: Container>(c: T) -> Option<T::Item> { c.first() }

fn first_or<T: Container>(c: T, fallback: T::Item) -> T::Item {
    match c.first() {
        Option::Some(v) => v,
        Option::None => fallback,
    }
}

fn need_show<X: Show>(x: X) -> String { x.show() }

fn show_any<T: Container>(c: T) -> String {
    match c.first() {
        Option::Some(v) => need_show(v),
        Option::None => "none",
    }
}

fn wrap_item(w: Wrap) -> Wrap::Item { w.value }

fn nested_first<T: Has>(h: T) -> Option<T::Inner::Item> { h.inner().first() }

fn main() {
    let w = Wrap { value: 7 }
    println("{}", w.show_first())
    let x: Int = first_or(w, 0)
    println("{}", x)
    let opt: Option<Wrap::Item> = first_of(w)
    println("{}", opt.unwrap())
    let bi = Boxed { value: 5 }
    let y: Int = first_of(bi).unwrap()
    println("{}", y)
    let bs = Boxed { value: "hi" }
    let s: String = first_or(bs, "none")
    println("{}", s)
    println("{}", show_any(bs))
    let o = Outer { inner: Boxed { value: "deep" } }
    let n: Option<String> = nested_first(o)
    println("{}", n.unwrap())
    let h = Holder { item: 3, items: [1, 2, 3], maybe: Option::Some(4), alias_field: 5 }
    println("{} {} {} {} {}", h.item, h.items.len(), h.items[1], h.maybe.unwrap(), h.alias_field)
    let q: <Wrap as Container>::Item = 42
    println("{}", q)
    println("{}", wrap_item(w))
}
