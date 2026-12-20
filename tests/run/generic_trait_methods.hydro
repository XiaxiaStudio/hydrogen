trait Show { fn show(self) -> String }
impl Show for Int { fn show(self) -> String { "i" + str(self) } }
impl Show for String { fn show(self) -> String { "s" + self } }
impl Show for Bool { fn show(self) -> String { if self { "true" } else { "false" } } }

trait Mapper {
    fn value(self) -> Int;
    fn map_with<U>(self, f: fn (Int) -> U) -> U { f(self.value()) }
    fn convert<U: Show>(self, f: fn (Int) -> U) -> String { "conv:" + f(self.value()).show() }
    fn label<U: Show>(self, tag: String, x: U) -> String { tag + "=" + x.show() }
}

struct Inc { base: Int }

impl Mapper for Inc {
    fn value(self) -> Int { self.base }
}

struct Dec { base: Int }

impl Mapper for Dec {
    fn value(self) -> Int { self.base }
    fn map_with<U>(self, f: fn (Int) -> U) -> U { f(0 - self.base) }
}

fn apply_twice<T: Mapper>(m: T, delta: Int) -> Int { m.map_with(|v| v + delta) }

fn describe<T: Mapper>(m: T) -> String { m.convert(|v| v * 3) }

fn tag_it<T: Mapper>(m: T) -> String { m.label("v", m.value()) }

struct Wrap { v: Int }

trait Container {
    type Item;
    fn first(self) -> Option<Self::Item>;
    fn map_item<U: Show>(self, f: fn (Self::Item) -> U) -> String {
        match self.first() {
            Option::Some(v) => f(v).show(),
            Option::None => "none",
        }
    }
}

impl Container for Wrap {
    type Item = Int;
    fn first(self) -> Option<Self::Item> { Option::Some(self.v) }
}

fn main() {
    let inc = Inc { base: 5 }
    let n: Int = inc.map_with(|x| x * 10)
    println("{}", n)
    println("{}", apply_twice(inc, 2))
    println("{}", describe(inc))
    println("{}", tag_it(inc))
    let dec = Dec { base: 4 }
    println("{}", dec.map_with(|x| x + 100))
    let d: Int = dec.map_with(|x| x * 2)
    println("{}", d)
    let w = Wrap { v: 6 }
    println("{}", w.map_item(|x| x + 1))
    println("{}", w.map_item(|x| "v" + str(x)))
    println("{}", w.map_item(|x| x > 3))
}
