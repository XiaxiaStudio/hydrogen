// A user-declared `struct Box<T>` shadows the built-in Box<T> for the whole
// program: `Box::new` resolves to the inherent static method, `get`/`set` are
// ordinary methods, formatting uses struct syntax, and no heap-cell
// indirection is involved.

trait Show { fn show(self) -> String }

struct Box<T> { value: T, tag: String }

impl <T> Box<T> {
    fn new(v: T) -> Box<T> { Box { value: v, tag: "user" } }
    fn get(self) -> T { self.value }
    fn set(self, v: T) -> Box<T> { Box { value: v, tag: self.tag } }
    fn with_tag(self, t: String) -> Box<T> { Box { value: self.value, tag: t } }
}

impl Show for Int {
    fn show(self) -> String { "int:" + str(self) }
}

impl <T: Show> Show for Box<T> {
    fn show(self) -> String { "UB(" + self.value.show() + "," + self.tag + ")" }
}

fn main() {
    let b: Box<Int> = Box::new(5)
    println("{} {} {} {}", b, b.get(), b.tag, b.with_tag("t"))
    let nested: Box<Box<Int>> = Box::new(Box::new(7))
    println("{} {} {}", nested, nested.get().get(), nested.show())
    let bb: Box<Int> = b
    println("copy_like={} tag_eq={}", bb.value == b.value, bb.tag == b.tag)
    let updated = b.set(8)
    println("set: {} get={} old={}", updated, updated.get(), b.value)
    let nb = Box::new("str")
    println("{} {}", nb, nb.get())
    println("eq_fields={}", b.value == 5 && b.tag == "user")
}
