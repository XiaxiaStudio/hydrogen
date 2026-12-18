trait Show { fn show(self) -> String }
trait Other { fn show(self) -> String }

impl Show for String {
    fn show(self) -> String { "str:" + self }
}

impl Other for String {
    fn show(self) -> String { "other:" + self }
}

impl Show for Bool {
    fn show(self) -> String { if self { "true!" } else { "false!" } }
}

struct P { x: Int }
impl P { fn show(self) -> String { "inherent" } }
impl Show for P { fn show(self) -> String { "trait" } }

fn twice<T: Show>(v: T) -> String { v.show() + "/" + v.show() }

fn main() -> Int {
    println("{}", twice("hi"))
    println("{}", twice(true))
    let p = P { x: 1 }
    println("{}", p.show())
    println("{}", twice(p))
    0
}
