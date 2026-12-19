// 探针：trait 默认方法（省略/覆盖/泛型 impl 覆盖/多 trait 参数/Self 参数与返回/原始类型 impl）
trait Labelled {
    fn label(self) -> String
    fn tag(self) -> String { "<" + self.label() + ">" }
    fn tagged_twice(self) -> String { self.tag() + self.tag() }
    fn echo(self, other: Self) -> Self { other }
    fn echo_tag(self) -> String { self.echo(self).tag() }
}

struct Pair<A, B> { a: A, b: B }
struct Tag { text: String }

impl Labelled for Tag {
    fn label(self) -> String { self.text }
}

impl <A: Labelled, B> Labelled for Pair<A, B> {
    fn label(self) -> String { self.a.label() }
    fn tag(self) -> String { "Pair[" + self.label() + "]" }
}

impl Labelled for String {
    fn label(self) -> String { "str(" + self + ")" }
}

fn show_it<T: Labelled>(x: T) -> String {
    x.tag() + "/" + x.tagged_twice() + "/" + x.echo_tag()
}

fn echo_back<T: Labelled>(a: T, b: T) -> T { a.echo(b) }

fn main() -> Int {
    let t = Tag { text: "hi" }
    println("{}", t.tag())
    println("{}", show_it(t))
    println("{}", echo_back(t, Tag { text: "bye" }).label())
    let p = Pair { a: Tag { text: "x" }, b: 42 }
    println("{}", p.tag())
    println("{}", p.tagged_twice())
    println("{}", show_it(p))
    println("{}", echo_back(p, Pair { a: Tag { text: "y" }, b: 7 }).label())
    println("{}", "abc".tag())
    println("{}", show_it("zz"))
    0
}
