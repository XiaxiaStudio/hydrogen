trait Show {
    fn show(self) -> String
    fn boom(self) -> Int { panic("trait boom: " + self.show()) }
}

struct P { x: Int }
impl Show for P {
    fn show(self) -> String { "P" + str(self.x) }
}

struct Wrapper<T> { inner: T }
impl <T: Show> Show for Wrapper<T> {
    fn show(self) -> String { "W(" + self.inner.show() + ")" }
}

fn main() {
    println("{}", Wrapper { inner: P { x: 3 } }.boom())
}
