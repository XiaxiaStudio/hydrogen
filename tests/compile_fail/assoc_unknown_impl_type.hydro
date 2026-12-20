trait Container {
    type Item;
    fn first(self) -> Option<Self::Item>
    }

struct Wrap { value: Int }

impl Container for Wrap {
    type Thing = Int;
    fn first(self) -> Option<Self::Item> { Option::Some(self.value) }
}

fn main() {}
