trait Container {
    type Item;
    fn first(self) -> Option<Self::Item>
    }

struct Wrap { value: Int }

impl Container for Wrap {
    type Item = Int;
    fn first(self) -> Option<Self::Item> { Option::Some(self.value) }
}

fn main() {
    let c: dyn Container = Wrap { value: 1 }
    println("{}", c.first())
}
