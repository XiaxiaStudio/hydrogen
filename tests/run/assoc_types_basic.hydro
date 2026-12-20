struct Wrap { value: Int }
struct Tag { name: String }
struct Empty {}

trait Container {
    type Item;
    fn first(self) -> Option<Self::Item>;
    fn describe(self) -> String {
        match self.first() {
            Option::Some(v) => "first=" + str(v),
            Option::None => "empty",
        }
    }
    fn is_empty(self) -> Bool {
        match self.first() {
            Option::Some(_) => false,
            Option::None => true,
        }
    }
}

impl Container for Wrap {
    type Item = Int;
    fn first(self) -> Option<Self::Item> { Option::Some(self.value) }
}

impl Container for Tag {
    type Item = String;
    fn first(self) -> Option<Self::Item> { Option::Some(self.name) }
    fn describe(self) -> String { "tag:" + self.name }
}

impl Container for Empty {
    type Item = Int;
    fn first(self) -> Option<Self::Item> { Option::None }
}

trait PairLike {
    type Left;
    type Right;
    fn left(self) -> Self::Left;
    fn right(self) -> Self::Right;
}

struct PairVal { a: Int, b: String }

impl PairLike for PairVal {
    type Left = Int;
    type Right = String;
    fn left(self) -> Self::Left { self.a }
    fn right(self) -> Self::Right { self.b }
}

fn main() {
    let w = Wrap { value: 7 }
    let t = Tag { name: "news" }
    let e = Empty {}
    println("{}", w.describe())
    println("{}", w.is_empty())
    println("{}", t.describe())
    println("{}", t.first().unwrap())
    println("{}", e.describe())
    println("{}", e.is_empty())
    let p = PairVal { a: 3, b: "three" }
    let l: Int = p.left()
    let r: String = p.right()
    println("{} {}", l, r)
    let item: Wrap::Item = 10
    println("{}", item)
    let opt: Option<Wrap::Item> = Option::Some(item)
    println("{}", opt.unwrap())
}
